#include "StreamingCells.hpp"

#include "StreamedWorlds.hpp"

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/CellBake.hpp>
#include <engine/game/CellProxies.hpp>
#include <engine/game/Game.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Teams.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <limits>
#include <map>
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

	Entity Make(Store &store, const char *kind, const std::string &name, Entity parent, const Vector3 &at) {
		const Entity made = store.CreateInstance(engine::ecs::Classes::Find(Name(kind)), name);
		REQUIRE(store.SetParent(made, parent));
		Set(store, made, "Position", at);
		return made;
	}

	// A streamed world with nothing in it.
	Entity BuildStreamed(Store &store, const Vector3 &cell, float range) {
		const Entity workspace = engine::scene::InstallServices(store);
		const Entity service = engine::scene::WorldStreamingServiceOf(store);
		Set(store, service, "CellSize", cell);
		Set(store, service, "StreamingRange", range);
		Set(store, service, "LeaveRange", range + 5.0f);
		Set(store, service, "NearRange", 5.0f);
		Set(store, service, "SimulationRange", 10.0f);
		Set(store, service, "Enabled", true);
		return workspace;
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

TEST_CASE(
	"splitting and merging cells keeps what was set on them, and undo is exact", "[studio][streaming]"
) {
	using engine::scene::StreamingCellDeclaration;
	StreamingJobs jobs;
	engine::game::RegisterGameClasses();
	engine::world::Universe universe;
	const auto world = universe.Create({.Name = Name("Town")});
	studio::CommandLog commands(universe);
	Entity sign;
	universe.Enter(world, [&](Store &store) {
		const Entity workspace = BuildStreamed(store, {16.0f, 16.0f, 16.0f}, 15.0f);
		(void)Make(store, "Part", "House", workspace, {1.0f, 1.0f, 1.0f});
		(void)Make(store, "Part", "Shed", workspace, {9.0f, 1.0f, 1.0f});
		(void)Make(store, "Part", "Well", workspace, {-33.0f, 1.0f, 1.0f});
		sign = Make(store, "Part", "Sign", workspace, {1.0f, 2.0f, 1.0f});
		Set(store, sign, "StreamingMode", Name("AlwaysLoaded"));
		(void)engine::scene::DeclareCells(store);
		store.Each<StreamingCellDeclaration>([&](Entity, StreamingCellDeclaration &cell) {
			if (cell.Coordinate != engine::world::CellCoordinate{-3, 0, 0}) return;
			cell.Simulation = engine::world::CellSimulation::SuspendWhenEmpty;
			cell.PriorityBias = 2.5f;
			cell.Placeholder = sign;
		});
	});
	// Every cell, what is set on it and how many subtrees it has.
	const auto shape = [&] {
		std::vector<std::string> out;
		universe.Enter(world, [&](Store &store) {
			(void)engine::scene::AssignCells(store);
			std::vector<studio::StreamingCellRow> rows;
			studio::StreamingCounters counters;
			studio::ReadStreamingCells(store, rows, counters);
			const auto settings = engine::scene::StreamingSettingsOf(store);
			out.push_back(std::to_string(settings.CellSize.X));
			for (const auto &row : rows)
				out.push_back(
					row.Name + " " + engine::world::Describe(row.Declaration.Simulation) + " " +
					std::to_string(row.Declaration.PriorityBias) + " " +
					(row.Declaration.Placeholder == sign ? "sign " : "") + std::to_string(row.Members)
				);
		});
		return out;
	};
	studio::ResizedCells resized;
	const auto resize = [&](bool split) {
		return Record(universe, world, commands, [&](Store &store) {
			resized = studio::ResizeStreamingCells(store, world, split, commands);
			return resized.Refused.empty();
		});
	};

	const std::vector<std::string> whole = shape();
	REQUIRE(whole.size() == 3);
	REQUIRE(resize(true));
	CHECK(resized.Before == 2);
	// The house and the shed part, and the well's cell gives all eight of its
	// own what was set on it.
	CHECK(resized.After == 10);
	CHECK_FALSE(resized.WasBaked);
	const std::vector<std::string> halves = shape();
	CHECK(std::count_if(halves.begin(), halves.end(), [](const std::string &row) {
			  return row.find("2.500000 sign") != std::string::npos;
		  }) == 8);
	CHECK(
		std::ranges::find(
			halves,
			"Town/cell/0/0/0 " +
				std::string(engine::world::Describe(engine::world::CellSimulation::Automatic)) + " 0.000000 1"
		) != halves.end()
	);

	// Back together is what it was, and so is every step of undo and redo.
	REQUIRE(resize(false));
	CHECK(shape() == whole);
	REQUIRE(commands.Undo());
	CHECK(shape() == halves);
	REQUIRE(commands.Undo());
	CHECK(shape() == whole);
	REQUIRE(commands.Redo());
	CHECK(shape() == halves);

	// Two of the eight set apart: nothing is joined, and nothing is touched.
	universe.Enter(world, [&](Store &store) {
		bool first = true;
		store.Each<StreamingCellDeclaration>([&](Entity, StreamingCellDeclaration &cell) {
			if (cell.PriorityBias == 0.0f || !first) return;
			cell.PriorityBias = 7.0f;
			first = false;
		});
	});
	const std::vector<std::string> apart = shape();
	CHECK_FALSE(resize(false));
	CHECK(resized.Refused.find("set differently") != std::string::npos);
	CHECK(shape() == apart);
	// Eight metres is the last that can be halved.
	REQUIRE(resize(true));
	const std::vector<std::string> smallest = shape();
	CHECK_FALSE(resize(true));
	CHECK(resized.Refused.find("4 m") != std::string::npos);
	CHECK(shape() == smallest);
}

TEST_CASE("a cell being edited in a running world is neither rested nor stored", "[studio][streaming]") {
	using engine::world::CellCoordinate;
	StreamingJobs jobs;
	engine::game::RegisterGameClasses();
	Store store("Town");
	const Entity workspace = BuildStreamed(store, {10.0f, 10.0f, 10.0f}, 15.0f);
	Set(store, engine::scene::WorldStreamingServiceOf(store), "Simulation", Name("SuspendWhenEmpty"));
	const Entity far = Make(store, "Part", "Far", workspace, {505.0f, 5.0f, 5.0f});
	(void)Make(store, "Part", "Other", workspace, {705.0f, 5.0f, 5.0f});
	(void)engine::scene::DeclareCells(store);

	studio::EditedCells held;
	const Entity selected[] = {far, far, workspace};
	// An edit world holds every cell, so there is nothing to hold.
	studio::HoldEditedCells(store, selected, held);
	CHECK(held.Cells.empty());

	const auto run = [&](int ticks, std::span<const Entity> selection) {
		for (int tick = 0; tick < ticks; tick++) {
			store.AdvanceTick(1.0f / 60.0f);
			studio::HoldEditedCells(store, selection, held);
			engine::scene::StepCellSimulation(store, {});
		}
		std::map<CellCoordinate, engine::scene::CellRing> rings;
		const auto *activities = store.Resource<engine::scene::CellActivities>();
		REQUIRE(activities != nullptr);
		for (const CellCoordinate cell : {CellCoordinate{50, 0, 0}, CellCoordinate{70, 0, 0}})
			if (const auto *activity = activities->Find(cell)) rings[cell] = activity->Ring;
		return rings;
	};
	auto rings = run(120, {});
	CHECK(rings[{50, 0, 0}] == engine::scene::CellRing::Resting);
	// Longer than one lease lasts, so it was renewed.
	rings = run(600, selected);
	CHECK(held.Cells == std::vector{CellCoordinate{50, 0, 0}});
	CHECK(rings[{50, 0, 0}] == engine::scene::CellRing::Running);
	CHECK(rings[{70, 0, 0}] == engine::scene::CellRing::Resting);
	REQUIRE(store.Resource<engine::scene::StreamingLeases>() != nullptr);
	CHECK(store.Resource<engine::scene::StreamingLeases>()->Leases.size() == 1);
	// The overlay draws its box and the world's own camera, not the edit eye.
	const Vector3 eye{-300.0f, 5.0f, 5.0f};
	const auto sources = studio::StreamingSourcesOf(store, true, eye);
	REQUIRE(sources.size() == 2);
	CHECK(sources[0].Kind == engine::world::InterestKind::StudioPreview);
	CHECK_FALSE(sources[0].Position == eye);
	CHECK(sources[0].HalfExtent == Vector3{});
	CHECK(sources[1].Position == Vector3{505.0f, 5.0f, 5.0f});
	CHECK(sources[1].HalfExtent.X > 4.0f);
	// Let go of, it rests again and no lease is left.
	rings = run(600, {});
	CHECK(rings[{50, 0, 0}] == engine::scene::CellRing::Resting);
	CHECK(store.Resource<engine::scene::StreamingLeases>()->Leases.empty());
}

TEST_CASE("the wormhole preview counts the cells only a mouth asks for", "[studio][streaming]") {
	StreamingJobs jobs;
	engine::game::RegisterGameClasses();
	Store store("Town");
	const Entity workspace = BuildStreamed(store, {10.0f, 10.0f, 10.0f}, 40.0f);
	for (int at = 0; at < 4; at++) {
		(void)Make(store, "Part", "Near", workspace, {5.0f + 10.0f * static_cast<float>(at), 5.0f, 5.0f});
		(void)Make(store, "Part", "Far", workspace, {1005.0f + 10.0f * static_cast<float>(at), 5.0f, 5.0f});
	}
	const Entity here = Make(store, "Wormhole", "Here", workspace, {15.0f, 5.0f, 5.0f});
	const Entity there = Make(store, "Wormhole", "There", workspace, {1005.0f, 5.0f, 5.0f});
	for (const Entity mouth : {here, there})
		Set(store, mouth, "StreamingMode", Name("AlwaysLoaded"));
	(void)engine::scene::DeclareCells(store);
	const std::vector<Vector3> path = {
		{5.0f, 5.0f, 5.0f},
		{5'000.0f, 5.0f, 5.0f},
		{std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f},
	};

	// Nothing is linked yet: no cost, and both mouths are told.
	studio::StreamingPortalCost cost = studio::PreviewPortalCost(store, path);
	CHECK(cost.Points == 2);
	CHECK(cost.Mouths == 0);
	CHECK(cost.PeakCells == 4);
	CHECK(cost.PeakExtraCells == 0);
	std::vector<std::string> issues = studio::ValidateStreaming(store);
	CHECK(std::ranges::count(issues, "Here: this wormhole leads nowhere") == 1);
	CHECK(std::ranges::count(issues, "There: this wormhole leads nowhere") == 1);

	store.GetMutable<engine::scene::Wormhole>(here)->Destination = there;
	cost = studio::PreviewPortalCost(store, path);
	CHECK(cost.Mouths == 2);
	CHECK(cost.OtherWorlds == 0);
	CHECK(cost.Worst.Views == 1);
	CHECK(cost.Worst.Deepest == 1);
	CHECK(cost.PeakExtraCells > 0);
	CHECK(cost.PeakExtraCells <= 4);
	CHECK(cost.PeakExtraInstances == cost.PeakExtraCells);
	CHECK(cost.PeakCells == 4 + cost.PeakExtraCells);
	CHECK(cost.Where == path[0]);
	// The overlay draws the player and the one far side it sees.
	const auto sources = studio::StreamingSourcesOf(store, false, path[0]);
	REQUIRE(sources.size() >= 2);
	CHECK(sources[0].Position == path[0]);
	CHECK(sources[0].EnterRange == 40.0f);
	CHECK(std::ranges::count_if(sources, [](const engine::world::InterestSource &source) {
			  return source.Kind == engine::world::InterestKind::Portal && source.EnterRange < 40.0f;
		  }) >= 1);
	issues = studio::ValidateStreaming(store);
	CHECK(std::ranges::none_of(issues, [](const std::string &issue) {
		return issue.find("wormhole") != std::string::npos;
	}));

	// A mouth to a world that is not in this game.
	store.GetMutable<engine::scene::Wormhole>(here)->DestinationWorld = Name("Moon");
	issues = studio::ValidateStreaming(store, [](Name name) { return name != Name("Moon"); });
	CHECK(std::ranges::count(issues, "Here: it leads to world 'Moon', which is not here") == 1);
	CHECK(studio::PreviewPortalCost(store, path).OtherWorlds == 1);
}

TEST_CASE("validate says when one world is too wide for one origin", "[studio][streaming]") {
	Store store("Wide");
	engine::scene::RegisterSceneComponents();
	engine::scene::RegisterSceneClasses();
	const Entity workspace = engine::scene::InstallServices(store);
	const Entity service = engine::scene::WorldStreamingServiceOf(store);
	const auto pad = [&](float x) {
		const Entity made = store.CreateInstance(engine::ecs::Classes::Find(Name("SpawnLocation")), "Spawn");
		REQUIRE(store.SetParent(made, workspace));
		store.GetMutable<engine::scene::Transform>(made)->Frame.Position = {x, 1.0f, 0.0f};
		return made;
	};
	const auto says = [&](std::string_view part) {
		return std::ranges::count_if(studio::ValidateStreaming(store), [&](const std::string &issue) {
			return issue.find(part) != std::string::npos;
		});
	};
	(void)pad(0.0f);
	const Entity far = pad(6'000.0f);
	(void)engine::scene::DeclareCells(store);
	CHECK(says("origin") == 0);
	store.GetMutable<engine::scene::Transform>(far)->Frame.Position.X = 40'000.0f;
	(void)engine::scene::DeclareCells(store);
	CHECK(says("spawns in one world are 40.0 km apart, and one origin serves 8.2 km") == 1);
	CHECK(says("cells reach 40 km from the world's origin") == 1);
	store.GetMutable<engine::scene::StreamingSettings>(service)->OriginDistance = 2'048.0f;
	CHECK(says("cells reach") == 0);
	CHECK(says("OriginDistance does nothing") == 0);
	const Entity mouth = store.CreateInstance(engine::ecs::Classes::Find(Name("Wormhole")), "Gate");
	store.GetMutable<engine::scene::Wormhole>(mouth)->DestinationWorld = Name("Moon");
	CHECK(says("OriginDistance does nothing while a wormhole to another world keeps") == 1);
}

TEST_CASE("the panel knows regions and groups", "[studio][streaming][region]") {
	using engine::world::CellCoordinate;
	using engine::world::GroupCell;
	StreamingJobs jobs;
	engine::game::RegisterGameClasses();
	engine::world::Universe universe;
	const auto world = universe.Create({.Name = Name("Town")});
	studio::CommandLog commands(universe);
	Entity floor;
	Entity dungeon;
	Entity workspace;
	const auto region = [&](Store &store, const char *name, const Vector3 &at, const Vector3 &size) {
		const Entity made = store.CreateInstance(engine::scene::StreamingRegionClass(), name);
		REQUIRE(store.SetParent(made, workspace));
		store.GetMutable<engine::scene::Transform>(made)->Frame.Position = at;
		Set(store, made, "Size", size);
		return made;
	};
	universe.Enter(world, [&](Store &store) {
		workspace = BuildStreamed(store, {16.0f, 16.0f, 16.0f}, 12.0f);
		(void)Make(store, "Part", "Street", workspace, {8.0f, 14.0f, 8.0f});
		floor = Make(store, "Part", "Floor", workspace, {8.0f, 2.0f, 8.0f});
		dungeon = region(store, "Dungeon", {8.0f, 4.0f, 8.0f}, {12.0f, 6.0f, 12.0f});
		Set(store, dungeon, "Group", true);
		Set(store, dungeon, "Load", Name("Inside"));
		const Entity mill = region(store, "Mill", {208.0f, 8.0f, 8.0f}, {10.0f, 10.0f, 10.0f});
		Set(store, mill, "Shape", Name("Ball"));
		(void)Make(store, "Part", "Sail", workspace, {208.0f, 8.0f, 8.0f});
	});
	const auto declare = [&](Store &store) {
		const studio::DeclaredCells made = studio::DeclareStreamingCells(store, world, commands);
		return made.Declared + made.Removed != 0;
	};
	REQUIRE(Record(universe, world, commands, declare));
	std::vector<studio::StreamingCellRow> rows;
	const auto names = [&] {
		std::vector<std::string> out;
		studio::StreamingCounters counters;
		universe.Enter(world, [&](Store &store) { studio::ReadStreamingCells(store, rows, counters); });
		for (const auto &row : rows)
			out.push_back(row.Name);
		std::sort(out.begin(), out.end());
		return out;
	};
	const std::vector<std::string> whole{"Town/cell/0/0/0", "Town/cell/13/0/0", "Town/group/1"};
	CHECK(names() == whole);
	for (const auto &row : rows)
		if (row.Declaration.Coordinate == GroupCell(1)) {
			CHECK(row.Members == 1);
			CHECK(row.Bounds.Minimum == Vector3{2.0f, 1.0f, 2.0f});
		}
	universe.Enter(world, [&](Store &store) {
		const auto regions = studio::ReadStreamingRegions(store);
		REQUIRE(regions.size() == 2);
		CHECK((regions[0].Name == "Dungeon" && regions[0].Settings.Group && regions[0].Instance == dungeon));
		CHECK((regions[1].Name == "Mill" && regions[1].Volume.Ball && !regions[1].Asked));
		CHECK(studio::CellMembersOf(store, GroupCell(1)) == std::vector{floor});

		// Somebody on the street asks for the street and the mill, and only
		// somebody in the dungeon for that.
		const std::vector<Vector3> street{{8.0f, 14.0f, 8.0f}};
		CHECK(studio::SimulateStreamingBudget(store, street).PeakCells == 2);
		CHECK(studio::PreviewPortalCost(store, street).PeakCells == 2);
		const std::vector<Vector3> below{{8.0f, 4.0f, 8.0f}};
		CHECK(studio::SimulateStreamingBudget(store, below).PeakCells == 3);
		CHECK(studio::PreviewPortalCost(store, below).PeakCells == 3);
	});

	// An empty group keeps its cell, and cells of another size leave it alone.
	universe.Enter(world, [&](Store &store) { Set(store, floor, "Position", Vector3{8.0f, 14.0f, 8.0f}); });
	CHECK_FALSE(Record(universe, world, commands, declare));
	CHECK(names() == whole);
	universe.Enter(world, [&](Store &store) {
		Set(store, floor, "Position", Vector3{8.0f, 2.0f, 8.0f});
		for (const auto &row : rows)
			if (row.Declaration.Coordinate == GroupCell(1)) Set(store, row.Row, "PriorityBias", 2.0f);
	});
	REQUIRE(Record(universe, world, commands, [&](Store &store) {
		const studio::ResizedCells resized = studio::ResizeStreamingCells(store, world, false, commands);
		INFO(resized.Refused);
		CHECK(resized.Refused.empty());
		return true;
	}));
	CHECK(names() == std::vector<std::string>{"Town/cell/0/0/0", "Town/cell/6/0/0", "Town/group/1"});
	for (const auto &row : rows)
		if (row.Declaration.Coordinate == GroupCell(1)) CHECK(row.Declaration.PriorityBias == 2.0f);

	universe.Enter(world, [&](Store &store) {
		// Editing what is in a group holds the group, which nothing else would.
		Set(store, engine::scene::WorldStreamingServiceOf(store), "GraceSeconds", 0.1f);
		const auto step = [&](int ticks, std::span<const Entity> selection) {
			static studio::EditedCells held;
			for (int tick = 0; tick < ticks; tick++) {
				store.AdvanceTick(1.0f / 60.0f);
				studio::HoldEditedCells(store, selection, held);
				engine::scene::StepCellSimulation(store, {});
			}
		};
		step(30, {});
		CHECK_FALSE(store.ClassOf(floor).IsValid());
		REQUIRE(engine::scene::ReadyCellAt(store, {8.0f, 4.0f, 8.0f}));
		const Entity selected[] = {floor};
		step(120, selected);
		CHECK(store.ClassOf(floor).IsValid());

		// What cannot count is said, with the reason.
		const Entity car = Make(store, "Model", "Car", workspace, {});
		const Entity lost = region(store, "Boot", {0.0f, 0.0f, 0.0f}, {2.0f, 2.0f, 2.0f});
		REQUIRE(store.SetParent(lost, car));
		(void)engine::scene::NumberRegions(store);
		const auto says = [&](std::string_view part) {
			return std::ranges::count_if(studio::ValidateStreaming(store), [&](const std::string &issue) {
				return issue.find(part) != std::string::npos;
			});
		};
		CHECK(says("Boot: it is in 'Car', which streams itself") == 1);
		CHECK(says("Dungeon:") == 0);
	});
}

TEST_CASE("the panel bakes proxies, previews them, and undo is exact", "[studio][streaming][proxy]") {
	StreamingJobs jobs;
	engine::game::RegisterGameClasses();
	engine::world::Universe universe;
	const auto world = universe.Create({.Name = Name("Town")});
	studio::CommandLog commands(universe);
	std::vector<Entity> houses;
	universe.Enter(world, [&](Store &store) {
		const Entity workspace = BuildStreamed(store, {16.0f, 16.0f, 16.0f}, 15.0f);
		for (int x = 0; x < 6; x++) {
			houses.push_back(
				Make(store, "Part", "House", workspace, {static_cast<float>(x) * 16.0f + 8.0f, 8.0f, 8.0f})
			);
			Set(store, houses.back(), "Size", Vector3{8.0f, 8.0f, 8.0f});
			Set(store, houses.back(), "Anchored", true);
		}
		(void)engine::scene::DeclareCells(store);
	});
	const std::filesystem::path baked = std::filesystem::temp_directory_path() / "studio-cell-proxies";
	std::filesystem::remove_all(baked);
	const auto bake = [&] {
		std::string error;
		studio::WorldProxyBake running;
		universe.Enter(world, [&](Store &store) {
			running = studio::BeginProxyBake(store, "Town", commands.HistoryRevision(), baked, false);
			auto step = studio::WorldBakeStep::Working;
			while (step == studio::WorldBakeStep::Working)
				step = studio::StepProxyBake(running, store, commands.HistoryRevision(), baked, 0.0, error);
			INFO(error);
			REQUIRE(step == studio::WorldBakeStep::Done);
		});
		REQUIRE(Record(universe, world, commands, [&](Store &store) {
			const bool placed = studio::FinishProxyBake(running, store, world, commands, error);
			INFO(error);
			CHECK(placed);
			return placed;
		}));
		return running.Baker->Report();
	};
	const auto proxies = [&] {
		std::vector<std::string> out;
		universe.Enter(world, [&](Store &store) {
			std::vector<studio::StreamingCellRow> rows;
			studio::StreamingCounters counters;
			studio::ReadStreamingCells(store, rows, counters);
			for (const auto &row : rows)
				out.push_back(row.Proxy);
		});
		return out;
	};
	const auto says = [&](std::string_view part) {
		bool found = false;
		universe.Enter(world, [&](Store &store) {
			// As the panel's check does.
			(void)engine::scene::AssignCells(store);
			for (const std::string &issue : studio::ValidateStreaming(store, {}, [&](std::string_view name) {
					 return std::filesystem::exists(baked / name);
				 }))
				if (issue.find(part) != std::string::npos) {
					UNSCOPED_INFO(issue);
					found = true;
				}
		});
		return found;
	};
	const std::vector<std::string> none(6, "-");
	const std::vector<std::string> all(6, "cell, block");
	CHECK(proxies() == none);
	CHECK_FALSE(says("proxy"));
	const auto first = bake();
	CHECK(first.Baked.size() == 8);
	CHECK(std::filesystem::exists(baked / first.Baked[0].MeshContent));
	CHECK(proxies() == all);
	CHECK_FALSE(says("proxy"));
	REQUIRE(commands.Undo());
	CHECK(proxies() == none);
	REQUIRE(commands.Redo());
	CHECK(proxies() == all);

	// A bake of a world edited meanwhile puts nothing in it.
	universe.Enter(world, [&](Store &store) {
		studio::WorldProxyBake late =
			studio::BeginProxyBake(store, "Town", commands.HistoryRevision(), baked, true);
		std::string error;
		CHECK(
			studio::StepProxyBake(late, store, commands.HistoryRevision() + 1, baked, 1.0, error) ==
			studio::WorldBakeStep::Failed
		);
		CHECK(error.find("edited") != std::string::npos);
	});

	// A house that moves inside its cell is named, and baking again makes its two.
	universe.Enter(world, [&](Store &store) {
		Set(store, houses[2], "Position", Vector3{40.0f, 9.0f, 8.0f});
	});
	CHECK(says("1 cell(s) have a proxy that is out of date"));
	CHECK(bake().Baked.size() == 2);
	CHECK_FALSE(says("proxy"));

	// The files from before the move are still there for an undo, and one that is
	// lost is named and made again.
	CHECK(std::ranges::all_of(first.Baked, [&](const engine::game::BakedProxy &proxy) {
		return std::filesystem::exists(baked / proxy.MeshContent) &&
			   std::filesystem::exists(baked / proxy.PictureContent);
	}));
	std::filesystem::remove(baked / first.Baked[0].PictureContent);
	CHECK(says("1 file(s) of the proxies are not in the content store"));
	CHECK(bake().Baked.size() == 1);
	CHECK_FALSE(says("prox"));

	// Each view draws every cell once and leaves nothing behind.
	const auto drawn = [&](studio::StandInPreview preview) {
		std::pair<size_t, size_t> out;
		universe.Enter(world, [&](Store &store) {
			studio::ShowStandIns(store, preview);
			for (const Entity house : houses)
				out.first += engine::scene::LocalTransparencyOf(store, house) == 0.0f;
			out.second = store.CountMatching<engine::scene::LocalReveal>();
		});
		return out;
	};
	CHECK(drawn(studio::StandInPreview::Near) == std::pair<size_t, size_t>{0, 6});
	CHECK(drawn(studio::StandInPreview::Far) == std::pair<size_t, size_t>{0, 2});
	CHECK(drawn(studio::StandInPreview::Cells) == std::pair<size_t, size_t>{6, 0});

	// Proxies are of cells of one size, so another size takes them away, and undo
	// brings them back with every cell pointing at its own.
	bool had = false;
	REQUIRE(Record(universe, world, commands, [&](Store &store) {
		const studio::ResizedCells resized = studio::ResizeStreamingCells(store, world, false, commands);
		had = resized.HadProxies;
		return resized.Refused.empty();
	}));
	CHECK(had);
	CHECK(proxies() == std::vector<std::string>(3, "-"));
	universe.Enter(world, [&](Store &store) {
		CHECK(engine::game::CellProxyFolder(store) == engine::ecs::NULL_ENTITY);
	});
	REQUIRE(commands.Undo());
	CHECK(proxies() == all);
	CHECK_FALSE(says("proxy"));
	std::filesystem::remove_all(baked);
}
