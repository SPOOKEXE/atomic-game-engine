// A cell that rests goes from shard to shard while hosts are killed at every step of
// its way, and all that is in it is in one of them in every tick.

#include "ShardRig.hpp"
#include "SpoiledFrame.hpp"

#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Shelf.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/script/Instances.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <set>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.game.shardcells")
TEST_DEPENDS("engine.game.shardcrossing")
TEST_DEPENDS("engine.world.cellmover")

using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using namespace engine;
using namespace engine::world;
using namespace shard_rig;

namespace {
	constexpr uint64_t AUTHORED = 9;
	constexpr int CRATES = 24;
	// Makes the cell more than two pieces long.
	constexpr int PEBBLES = 2'000;
	constexpr CellUnit HOUSE{3, 0, 0};

	template <class T> void Set(Store &store, Entity row, std::string_view property, const T &value) {
		REQUIRE(store.SetProperty(row, Name(property), &value, sizeof(T)));
	}

	Entity Body(Store &store, std::string_view name, Vector3 at) {
		const Entity body = store.CreateInstance(Classes::Find(Name("Part")), name);
		(void)store.SetParent(body, scene::WorkspaceOf(store));
		store.Set(body, scene::Transform{CFrame(at)});
		return body;
	}

	// Every shard loaded the same file, so a crate has one handle in all of them. A stored
	// cell is asked for these, because its keys are in its bytes.
	struct Handles {
		std::mutex Lock;
		std::set<uint64_t> Known;
	};
	Handles &CrateHandles() {
		static Handles handles;
		return handles;
	}

	// Two thirds of the crates are in the house, which is the east's, and the others
	// next to it and in the west. Nobody plays, so every cell comes to rest.
	void BuildTown(Store &store) {
		scene::RegisterSceneComponents();
		scene::RegisterSceneClasses();
		(void)script::ScriptClass();
		(void)scene::InstallServices(store);
		const Entity service = scene::WorldStreamingServiceOf(store);
		Set(store, service, "CellSize", Vector3{10.0f, 10.0f, 10.0f});
		Set(store, service, "Simulation", Name("SuspendWhenEmpty"));
		// So near that no shard has copies of the house.
		Set(store, service, "StreamingRange", 8.0f);
		Set(store, service, "LeaveRange", 8.0f);
		Set(store, service, "Enabled", true);
		for (int at = 0; at < CRATES; at++) {
			const float x = at % 3 != 0 ? 35.0f : at % 2 == 0 ? 25.0f : -25.0f;
			const Entity crate =
				Body(store, "crate" + std::to_string(at), {x, 5.0f, static_cast<float>(at % 9)});
			store.Set(crate, scene::Motion{});
			store.Set(crate, scene::BodyIdentity{{AUTHORED, static_cast<uint64_t>(at) + 1}, 1});
			ecs::AttributeValue note;
			note.Type = ecs::PropertyType::Double;
			note.Double = at;
			(void)ecs::SetAttribute(store, crate, Name("Number"), note);
			const Entity lid = store.CreateInstance(Classes::Find(Name("Part")), "lid");
			(void)store.SetParent(lid, crate);
			const std::lock_guard lock(CrateHandles().Lock);
			CrateHandles().Known.insert(crate.Id);
		}
		for (int at = 0; at < PEBBLES; at++)
			(void)Body(store, "pebble", {31.0f + static_cast<float>(at % 80) * 0.1f, 1.0f, 5.0f});
		(void)scene::AssignCells(store);
	}

	bool IsWhole(const Store &store, Entity body, const scene::BodyIdentity &identity) {
		ecs::AttributeValue note;
		return store.ParentOf(body) == scene::WorkspaceOf(store) &&
			   store.FindFirstChild(body, "lid") != NULL_ENTITY &&
			   ecs::GetAttribute(store, body, Name("Number"), note) &&
			   note.Double + 1.0 == static_cast<double>(identity.Key.Low);
	}

	Rig House() {
		return Rig(
			Town{
				BuildTown,
				[](ecs::Scheduler &systems, std::function<void(Store &)> census) {
					scene::RegisterCellSimulationSystem(systems, {});
					systems.Add("test.count", ecs::Phase::PostSimulation, std::move(census));
				},
				IsWhole,
				AUTHORED,
				CRATES,
				[](const Store &store) {
					std::vector<Entity> bodies;
					const auto *activities = store.Resource<scene::CellActivities>();
					if (activities == nullptr) return bodies;
					const std::lock_guard lock(CrateHandles().Lock);
					for (const scene::CellActivity &cell : activities->Cells)
						for (const Entity stored :
							 ecs::ShelvedInstances(cell.Contents).value_or(std::vector<Entity>{}))
							if (CrateHandles().Known.contains(stored.Id)) bodies.push_back(stored);
					return bodies;
				},
			}
		);
	}

	const CellMover &MovesOf(Rig &rig) {
		return *rig.Machine.MovesOf(Name("Town"));
	}
	uint32_t OwnerOf(Rig &rig) {
		return rig.Machine.TableOf(Name("Town"))->OwnerOf(HOUSE).Shard;
	}

	// Orders the house to a shard and ticks until something became of that.
	CellMover::Outcome Send(Rig &rig, uint32_t to) {
		std::string reason;
		const auto number = rig.Machine.MoveCell(Name("Town"), HOUSE, to, reason);
		INFO(reason);
		REQUIRE(number.has_value());
		for (int tries = 0; tries < 400 && rig.Wrong.empty(); tries++) {
			rig.Tick(1);
			if (!MovesOf(rig).Outcomes().empty() && MovesOf(rig).Outcomes().back().Asked.Number == *number)
				return MovesOf(rig).Outcomes().back();
		}
		INFO(rig.Wrong);
		FAIL("nothing became of the order");
		return {};
	}
}

TEST_CASE("a cell that rests goes to another shard and back with all that is in it", "[game][shards]") {
	Rig rig = House();
	rig.Tick(30);
	INFO(rig.Wrong);
	REQUIRE(rig.Wrong == "");
	REQUIRE(OwnerOf(rig) == 1);
	int checked = 0;
	for (const uint32_t to : {0u, 1u, 0u}) {
		const auto outcome = Send(rig, to);
		INFO(outcome.Reason);
		CHECK(outcome.Moved);
		CHECK(outcome.Bytes > 2 * cell_move_limits::PIECE_BYTES);
		// A tick for each piece and one or two more.
		CHECK(outcome.ClosedTicks < 16);
		CHECK(OwnerOf(rig) == to);
		// Bytes that would put something nowhere are not taken for a cell.
		const ShardTransferLog &log = *rig.Machine.TransfersOf(Name("Town"));
		if (const auto cell = log.CellDue(to, log.Sequence() - 1)) {
			const auto reads = scene::ShardTransfers().CheckCell;
			CHECK(reads(cell->Bytes));
			CHECK_FALSE(reads(spoiled_frame::WithoutRotation(cell->Bytes, {31.0f, 1.0f, 5.0f})));
			std::vector<std::byte> far(cell->Bytes.begin(), cell->Bytes.end());
			const double axis = 1e300;
			std::memcpy(far.data() + sizeof(uint32_t) + sizeof(uint16_t), &axis, sizeof(axis));
			CHECK_FALSE(reads(far));
			checked++;
		}
		// The log keeps the bytes until both have a checkpoint with the cell.
		rig.Tick(60);
		INFO(rig.Wrong);
		REQUIRE(rig.Wrong == "");
		CHECK_FALSE(rig.Machine.TransfersOf(Name("Town"))->HoldsCell());
	}
	CHECK(checked == 3);
	// What makes no sense is refused with a reason.
	std::string reason;
	CHECK_FALSE(rig.Machine.MoveCell(Name("Town"), HOUSE, 0, reason).has_value());
	CHECK(reason.find("already") != std::string::npos);
	CHECK_FALSE(rig.Machine.MoveCell(Name("Town"), HOUSE, 7, reason).has_value());
	CHECK_FALSE(rig.Machine.MoveCell(Name("Nowhere"), HOUSE, 1, reason).has_value());
}

TEST_CASE("a cell whose hosts are killed at any step of its way has one owner", "[game][shards]") {
	Rig rig = House();
	rig.LoseEvery = 401;
	rig.RepeatEvery = 5;
	rig.Tick(40);
	REQUIRE(rig.Wrong == "");
	const auto asks = [](CellMoveOperation operation) -> Fatal {
		return [operation](const TickExchangeCommand &command) {
			return std::ranges::any_of(command.Moves, [&](const CellMoveCommand &move) {
				return move.Operation == operation;
			});
		};
	};
	const auto tells = [](bool arriving) -> Fatal {
		return [arriving](const TickExchangeCommand &command) {
			return std::ranges::any_of(command.Transfers, [&](const ShardTransfer &transfer) {
				return transfer.Cell.has_value() && transfer.Arriving == arriving;
			});
		};
	};
	struct Step {
		const char *Name;
		// Whether the source dies of it, or the destination.
		bool Source;
		Fatal Fate;
	};
	const std::vector<Step> steps{
		{"check", false, asks(CellMoveOperation::Check)},
		{"seal", true, asks(CellMoveOperation::Seal)},
		{"read", true, asks(CellMoveOperation::Read)},
		{"stage", false, asks(CellMoveOperation::Stage)},
		{"publish", false, tells(true)},
		{"forget", true, tells(false)},
	};
	int killed = 0;
	for (const Step &step : steps) {
		for (const bool after : {false, true}) {
			INFO("step " << step.Name << " after " << after);
			const uint32_t from = OwnerOf(rig), to = 1 - from;
			Host *host = rig.RunsOn(step.Source ? from : to);
			REQUIRE(host != nullptr);
			host->Doom(step.Fate, after);
			const auto outcome = Send(rig, to);
			INFO(outcome.Reason);
			CHECK(outcome.Moved);
			// What dies of being told dies after the decision.
			rig.Tick(4);
			CHECK(host->Gone);
			CHECK(OwnerOf(rig) == to);
			// Long enough for both to have a checkpoint that holds.
			rig.Tick(60);
			INFO(rig.Wrong);
			REQUIRE(rig.Wrong == "");
			CHECK_FALSE(rig.Machine.TransfersOf(Name("Town"))->HoldsCell());
			killed++;
		}
	}
	// Settle: the bytes are only in the log and in one shard that has no checkpoint yet.
	for (const bool source : {false, true}) {
		INFO("settle, the source " << source);
		const uint32_t from = OwnerOf(rig), to = 1 - from;
		REQUIRE(Send(rig, to).Moved);
		REQUIRE(rig.Machine.TransfersOf(Name("Town"))->HoldsCell());
		Host *host = rig.RunsOn(source ? from : to);
		REQUIRE(host != nullptr);
		host->DoomAt(Stage::Begin, true);
		rig.Tick(80);
		CHECK(host->Gone);
		INFO(rig.Wrong);
		REQUIRE(rig.Wrong == "");
		CHECK(OwnerOf(rig) == to);
		killed++;
	}
	CHECK(killed == 14);
}
