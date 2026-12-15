#include "StreamingCells.hpp"

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <string>
#include <studio/Commands.hpp>
#include <vector>

TEST_SUITE_ID("studio.streaming_cells")
TEST_DEPENDS("engine.scene.worldstreaming")

using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;

namespace {
	struct StreamingJobs {
		StreamingJobs() {
			engine::parallel::Jobs::Start(1);
		}
		~StreamingJobs() {
			engine::parallel::Jobs::Stop();
		}
	};

	template <class T> void Set(Store &store, Entity instance, const char *property, const T &value) {
		REQUIRE(store.SetProperty(instance, Name(property), &value, sizeof(T)));
	}

	// Runs one recorded edit and answers whether it changed the world.
	template <class Body>
	bool Record(
		engine::world::Universe &universe,
		engine::world::WorldId world,
		studio::CommandLog &commands,
		Body &&body
	) {
		const auto recording = commands.TryBeginRecording("streaming");
		REQUIRE(recording.has_value());
		bool changed = false;
		universe.Enter(world, [&](Store &store) { changed = body(store); });
		REQUIRE(commands.FinishRecording(
			*recording, changed ? studio::FinishOperation::Commit : studio::FinishOperation::Cancel
		));
		return changed;
	}
}

TEST_CASE(
	"the streaming panel declares, moves, checks and budgets cells, and undo puts them back",
	"[studio][streaming]"
) {
	StreamingJobs jobs;
	engine::scene::RegisterSceneComponents();
	engine::scene::RegisterSceneClasses();
	engine::world::Universe universe;
	const auto world = universe.Create({.Name = Name("Town")});
	studio::CommandLog commands(universe);
	Entity house;
	Entity well;
	universe.Enter(world, [&](Store &store) {
		const Entity workspace = engine::scene::InstallServices(store);
		const Entity service = engine::scene::WorldStreamingServiceOf(store);
		Set(store, service, "CellSize", Vector3{10.0f, 10.0f, 10.0f});
		Set(store, service, "StreamingRange", 15.0f);
		Set(store, service, "LeaveRange", 25.0f);
		Set(store, service, "NearRange", 5.0f);
		Set(store, service, "SimulationRange", 10.0f);
		Set(store, service, "Enabled", true);
		const auto part = [&](const char *name, const Vector3 &at) {
			const Entity made = store.CreateInstance(engine::ecs::Classes::Find(Name("Part")), name);
			REQUIRE(store.SetParent(made, workspace));
			Set(store, made, "Position", at);
			Set(store, made, "Anchored", true);
			return made;
		};
		house = part("House", {5.0f, 5.0f, 5.0f});
		well = part("Well", {45.0f, 5.0f, 5.0f});
	});
	const auto read = [&] {
		std::vector<studio::StreamingCellRow> rows;
		studio::StreamingCounters counters;
		universe.Enter(world, [&](Store &store) { studio::ReadStreamingCells(store, rows, counters); });
		return std::pair{rows, counters};
	};
	const auto names = [&] {
		std::vector<std::string> out;
		for (const auto &row : read().first)
			out.push_back(row.Name);
		return out;
	};

	// One cell for each occupied one, in name order, and undo takes them away.
	studio::DeclaredCells made;
	REQUIRE(Record(universe, world, commands, [&](Store &store) {
		made = studio::DeclareStreamingCells(store, world, commands);
		return made.Declared + made.Removed != 0;
	}));
	CHECK(made.Declared == 2);
	CHECK(made.Removed == 0);
	CHECK(names() == std::vector<std::string>{"Town/cell/0/0/0", "Town/cell/4/0/0"});
	auto [rows, counters] = read();
	CHECK(counters.Declared == 2);
	CHECK(counters.Members == 2);
	CHECK(counters.Baked == 0);
	CHECK(rows[0].Members == 1);
	CHECK(rows[0].Instances == 1);
	CHECK_FALSE(rows[0].Live);
	CHECK(rows[0].Bounds.Minimum == Vector3{0.0f, 0.0f, 0.0f});
	REQUIRE(commands.Undo());
	CHECK(names().empty());
	REQUIRE(commands.Redo());
	CHECK(names().size() == 2);

	// Nothing moved, so nothing is recorded.
	CHECK_FALSE(Record(universe, world, commands, [&](Store &store) {
		made = studio::DeclareStreamingCells(store, world, commands);
		return made.Declared + made.Removed != 0;
	}));

	// The well moves on: its old cell goes, a new one comes, and undo restores
	// the old one.
	universe.Enter(world, [&](Store &store) { Set(store, well, "Position", Vector3{75.0f, 5.0f, 5.0f}); });
	REQUIRE(Record(universe, world, commands, [&](Store &store) {
		made = studio::DeclareStreamingCells(store, world, commands);
		return made.Declared + made.Removed != 0;
	}));
	CHECK(made.Declared == 1);
	CHECK(made.Removed == 1);
	CHECK(names() == std::vector<std::string>{"Town/cell/0/0/0", "Town/cell/7/0/0"});
	REQUIRE(commands.Undo());
	CHECK(names() == std::vector<std::string>{"Town/cell/0/0/0", "Town/cell/4/0/0"});
	REQUIRE(commands.Redo());

	// The house stays with the world, and undo gives it its cell back.
	size_t moved = 0;
	REQUIRE(Record(universe, world, commands, [&](Store &store) {
		const Entity both[] = {house, house};
		moved = studio::MoveToAlwaysLoaded(store, world, both, commands);
		return moved != 0;
	}));
	CHECK(moved == 1);
	universe.Enter(world, [&](Store &store) {
		CHECK_FALSE(store.Has<engine::scene::CellMember>(house));
		CHECK(studio::CellMembersOf(store, {0, 0, 0}).empty());
		CHECK(studio::CellMembersOf(store, {7, 0, 0}) == std::vector{well});
	});
	CHECK(read().second.Members == 1);
	REQUIRE(commands.Undo());
	universe.Enter(world, [&](Store &store) {
		(void)engine::scene::AssignCells(store);
		CHECK(studio::CellMembersOf(store, {0, 0, 0}) == std::vector{house});
	});

	// Checks: unbaked cells while streamed, then ranges that contradict.
	std::vector<std::string> issues;
	universe.Enter(world, [&](Store &store) { issues = studio::ValidateStreaming(store); });
	REQUIRE(issues.size() == 1);
	CHECK(issues[0].find("2 streamed cell(s) have no bundle") != std::string::npos);
	universe.Enter(world, [&](Store &store) {
		const Entity service = engine::scene::WorldStreamingServiceOf(store);
		Set(store, service, "LeaveRange", 12.0f);
		issues = studio::ValidateStreaming(store);
	});
	CHECK(issues.size() == 2);
	CHECK(issues[0].find("LeaveRange is shorter") != std::string::npos);

	// A walk from the house to the well and on, past the end of the grid's use.
	std::vector<Vector3> path;
	for (int step = 0; step <= 20; step++)
		path.push_back({static_cast<float>(step) * 5.0f, 5.0f, 5.0f});
	path.push_back({std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f});
	studio::StreamingBudget budget;
	universe.Enter(world, [&](Store &store) { budget = studio::SimulateStreamingBudget(store, path); });
	CHECK(budget.Points == 21);
	CHECK(budget.Touched == 2);
	CHECK(budget.PeakCells == 1);
	CHECK(budget.PeakInstances == 1);
	CHECK(budget.PeakArrivals == 1);
	CHECK(budget.OverCells == 0);
}
