// A cell goes from host to host while the host that gives it, or the one that takes
// it, is killed on the way. Then somebody comes to look at what is in it.

#include "../fixtures/ShardTown.hpp"

#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/CellMover.hpp>

#include <algorithm>

TEST_SUITE_ID("server.e2e.shardcells")
TEST_TIER("e2e")
TEST_DEPENDS("server.e2e.shardplayers")
TEST_DEPENDS("engine.game.shardcells")

namespace {
	using namespace engine;
	using namespace shard_town;

	constexpr int CRATES = 8;
	constexpr const char *SPLIT = "Town=x:0,3";
	// From forty to sixty metres, at the border of the last two shards.
	constexpr world::CellUnit HOUSE{2, 0, 0};
}

TEST_CASE(
	"a cell whose hosts are killed on its way is there once for who comes to it", "[server][hosts][shards]"
) {
	if (!std::filesystem::exists(ServerProgram())) SKIP("the server program was not built into this preset");
	const auto game = SaveTown("server-e2e-shard-cells.agame", [](Store &store, Entity workspace) {
		const Entity streaming = scene::WorldStreamingServiceOf(store);
		Put(store, streaming, "Simulation", Name("SuspendWhenEmpty"));
		for (int cell = -1; cell < 4; cell++)
			(void)Block(
				store,
				"floor" + std::to_string(cell + 1),
				workspace,
				{static_cast<float>(cell) * 20.0f + 10.0f, 1.0f, 10.0f},
				{19.0f, 1.0f, 19.0f}
			);
		const Entity pad = Make(store, "SpawnLocation", "pad", workspace);
		Put(store, pad, "Size", Vector3{4.0f, 1.0f, 4.0f});
		Put(store, pad, "Position", Vector3{30.0f, 1.1f, 10.0f});
		Put(store, pad, "Anchored", true);
		for (int at = 0; at < CRATES; at++)
			(void)Block(
				store,
				"crate" + std::to_string(at),
				workspace,
				{42.0f + static_cast<float>(at) * 2.0f, 2.6f, 10.0f},
				{1.0f, 1.0f, 1.0f},
				false
			);
	});

	server::Options options = TownOptions(game);
	options.SplitWorld = SPLIT;
	options.Listening = true;
	options.RemoteWorlds = {"Town~1", "Town~2"};
	options.GatherHosts = 2;
	server::Server driver;
	REQUIRE(driver.Initialise(options));
	std::map<std::string, std::unique_ptr<parallel::Process>> hosts;
	const auto join = [&] {
		const std::string name = "cells" + std::to_string(hosts.size());
		hosts[name] = std::make_unique<parallel::Process>();
		Join(*hosts[name], driver, name.c_str(), game, true, SPLIT);
	};
	join();
	join();
	const auto runs = [&] {
		return std::ranges::all_of(driver.Hosts()->Shards(), [&](const auto &place) {
			return place.Run != 0 &&
				   (!place.Host.IsValid() || driver.Hosts()->Hosts().StatusOf(place.Host).Linked);
		});
	};
	REQUIRE(Until(driver, {}, runs));

	const Name town("Town");
	const auto owner = [&] { return driver.Hosts()->TableOf(town)->OwnerOf(HOUSE).Shard; };
	REQUIRE(owner() == 1);
	struct Fate {
		world::CellMoveOperation At;
		bool Source;
	};
	size_t outcomes = 0;
	// In an order that takes two hosts from each shard. A third in a row holds a world down.
	for (const Fate fate : {
			 Fate{world::CellMoveOperation::Seal, true},
			 Fate{world::CellMoveOperation::Stage, true},
			 Fate{world::CellMoveOperation::Read, false},
			 Fate{world::CellMoveOperation::Stage, false},
		 }) {
		const uint32_t from = owner(), to = 3 - from;
		INFO(world::Describe(fate.At) << " and the " << (fate.Source ? "source" : "destination") << " dies");
		join();
		std::string reason;
		REQUIRE(driver.Hosts()->MoveCell(town, HOUSE, to, reason).has_value());
		const world::CellMover &moves = *driver.Hosts()->MovesOf(town);
		const auto done = [&] { return moves.Outcomes().size() > outcomes; };
		REQUIRE(Until(driver, {}, [&] {
			const auto now = moves.Current();
			return done() || (now && now->second == fate.At);
		}));
		const auto before = driver.Hosts()->Shards()[fate.Source ? from : to];
		hosts.at(std::string(before.Host.Text()))->Kill();
		REQUIRE(Until(driver, {}, done, 60));
		outcomes = moves.Outcomes().size();
		INFO(moves.Outcomes().back().Reason);
		CHECK(owner() == (moves.Outcomes().back().Moved ? to : from));
		REQUIRE(Until(
			driver,
			{},
			[&] { return driver.Hosts()->Shards()[fate.Source ? from : to].Run > before.Run && runs(); },
			60
		));
	}

	// Whoever comes now sees all of it once, from whichever shard has it.
	Player player(driver.ListeningOn().Port);
	const bool all = Until(
		driver,
		{&player},
		[&] {
			if (!player.Stands()) return false;
			for (int at = 0; at < CRATES; at++)
				if (player.Count("crate" + std::to_string(at)) != 1) return false;
			return true;
		},
		60
	);
	CAPTURE(player.World, player.Lost, owner());
	for (int at = 0; at < CRATES; at++)
		CHECK(player.Count("crate" + std::to_string(at)) == 1);
	CHECK(all);

	driver.Shutdown();
	for (auto &[name, host] : hosts) {
		host->Kill();
		host->Wait();
	}
	std::error_code ignored;
	std::filesystem::remove(game, ignored);
}
