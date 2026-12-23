// A cell that goes while somebody is in it: the player first, then the cell, and both
// in one shard in every tick. And what each shard says its cells cost.

#include "ShardHalves.hpp"

#include <engine/scene/Components.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/ShardPassenger.hpp>
#include <engine/scene/streaming/ShardPiles.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/CellBalance.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <string>

TEST_SUITE_ID("engine.game.shardbalance")
TEST_DEPENDS("engine.game.shardpiles")
TEST_DEPENDS("engine.game.shardcells")

using namespace shard_halves;

namespace {
	constexpr CellUnit SQUARE{0, 0, 0};
	constexpr int CRATES = 6;

	struct Square {
		Halves Town{[](Store &store) {
			// A cell only leaves a shard while it rests.
			Set(store, scene::WorldStreamingServiceOf(store), "Simulation", Name("SuspendWhenEmpty"));
			(void)Block(store, "floorwest", {-30.0f, 0.0f, 10.0f}, {59.0f, 1.0f, 20.0f}, true);
			(void)Block(store, "flooreast", {30.0f, 0.0f, 10.0f}, {59.0f, 1.0f, 20.0f}, true);
			for (int at = 0; at < CRATES; at++)
				(void)Block(
					store,
					"crate" + std::to_string(at),
					{4.0f + at * 2.5f, 1.5f, 15.0f},
					{1.0f, 1.0f, 1.0f},
					false
				);
		}};
		Entity Ann;
		// Whether each shard has her at the end of its tick. Between two she may be on her way.
		std::array<bool, 2> Has{};

		Square() {
			for (size_t shard = 0; shard < 2; shard++)
				(void)Town.Machine.Worlds().Enter(Town.Ids[shard], [&](Store &, ecs::Scheduler &systems) {
					systems.Add("test.ann", ecs::Phase::Replication, [this, shard](Store &store) {
						Has[shard] = scene::IsHere(store, Ann);
					});
				});
			Town.Tick(5);
			Ann = Town.In(1, [](Store &store) {
				const Entity player = scene::AddPlayer(store, "ann");
				(void)scene::LoadCharacter(store, player, CFrame(Vector3{8.0f, 4.0f, 5.0f}));
				return player;
			});
			Town.Tick(10);
		}

		// In how many shards she is real.
		int Real() const {
			return (Has[0] ? 1 : 0) + (Has[1] ? 1 : 0);
		}
		uint32_t Owner() {
			return Town.Machine.TableOf(Name("Town"))->OwnerOf(SQUARE).Shard;
		}
		const CellMover &Moves() {
			return *Town.Machine.MovesOf(Name("Town"));
		}
		void Ready(uint32_t shard) {
			(void)Town.In(
				Town.In(0, [&](Store &store) { return scene::IsHere(store, Ann); }) ? 0 : 1,
				[&](Store &store) {
					scene::ShardPassenger passenger;
					passenger.ReadyFor = shard + 1;
					store.Set(Ann, passenger);
					return true;
				}
			);
		}
	};
}

TEST_CASE("a cell goes to another shard with the player who is in it", "[game][shards][balance]") {
	Square square;
	REQUIRE(square.Owner() == 1);
	REQUIRE(square.Real() == 1);
	std::string reason;
	REQUIRE(square.Town.Machine.MoveCell(Name("Town"), SQUARE, 0, reason, true).has_value());
	square.Town.Tick(60);
	// Her client cannot follow yet, so it waits too, and she plays on.
	CHECK(square.Owner() == 1);
	CHECK(square.Moves().Outcomes().empty());
	CHECK(square.Town.In(1, [&](Store &store) {
		return scene::ShardsNear(store, {8.0f, 1.0f, 5.0f}, 0.5f);
	}) == std::vector<uint32_t>{0});

	square.Ready(0);
	int lost = 0, crossed = -1;
	for (int tick = 0; tick < 240 && square.Moves().Outcomes().empty(); tick++) {
		square.Town.Tick();
		lost += square.Real() != 1 ? 1 : 0;
		if (crossed < 0 && square.Town.In(0, [&](Store &store) { return scene::IsHere(store, square.Ann); }))
			crossed = tick;
		for (int at = 0; at < CRATES; at++)
			for (size_t shard = 0; shard < 2; shard++)
				if (const auto crate = square.Town.Of(shard, "crate" + std::to_string(at));
					crate.Here && !crate.Ghost)
					CHECK_FALSE(
						(square.Town.Of(1 - shard, "crate" + std::to_string(at)).Here &&
						 !square.Town.Of(1 - shard, "crate" + std::to_string(at)).Ghost)
					);
	}
	REQUIRE(square.Moves().Outcomes().size() == 1);
	INFO(square.Moves().Outcomes().back().Reason);
	CHECK(square.Moves().Outcomes().back().Moved);
	CHECK(crossed >= 0);
	CHECK(lost == 0);
	CHECK(square.Owner() == 0);

	// She stands in her own shard's cell again, with all that was in it.
	square.Town.Tick(30);
	CHECK(square.Real() == 1);
	(void)square.Town.In(0, [&](Store &store) {
		CHECK(scene::IsHere(store, square.Ann));
		const Entity body = scene::StreamedRootOf(store, scene::CharacterOf(store, square.Ann));
		CHECK_FALSE(store.Has<scene::ShardGuest>(body));
		return true;
	});
	for (int at = 0; at < CRATES; at++) {
		const auto crate = square.Town.Of(0, "crate" + std::to_string(at));
		CHECK(crate.Here);
		CHECK_FALSE(crate.Ghost);
		CHECK(crate.At.Y > 0.5f);
	}
}

TEST_CASE("each shard says what the cells at its border cost", "[game][shards][balance]") {
	Square square;
	CHECK(square.Town.Machine.LoadsOf(Name("Town")).empty());
	// So much that nothing has to go.
	square.Town.Machine.SetBalance({.BudgetMilliseconds = 1.0e6f});
	square.Town.Tick(2 * cell_balance_limits::REPORT_TICKS);
	const auto loads = square.Town.Machine.LoadsOf(Name("Town"));
	REQUIRE(loads.size() == 2);
	CHECK(loads[0].World == "Town");
	CHECK(loads[1].World == "Town~1");
	CHECK(loads[1].Milliseconds > 0.0f);
	const auto cell = std::ranges::find(loads[1].Cells, SQUARE, &CellLoad::Unit);
	REQUIRE(cell != loads[1].Cells.end());
	CHECK(cell->Players == 1);
	CHECK_FALSE(cell->Resting);
	CHECK(cell->Beside == 1);
	CHECK(cell->Milliseconds > 0.0f);
	CHECK(cell->Milliseconds <= loads[1].Milliseconds);
	CHECK(square.Moves().Idle());
}
