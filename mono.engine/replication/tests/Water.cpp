// The waves of a lake on a client: a boat floats on the server's sum and is drawn on the
// client's, so both have to hold the same settings whatever either would start with.

#include <engine/core/Name.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/Defaults.hpp>
#include <engine/replication/Replica.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <vector>

TEST_SUITE_ID("engine.replication.water")
TEST_DEPENDS("engine.replication.stream")
TEST_DEPENDS("engine.scene.waterbody")

using namespace engine;

namespace {
	// The immutable host policy may first be consumed by another suite.
	[[maybe_unused]] const bool WATER_REGISTERED = [] {
		scene::RegisterSceneClasses();
		return true;
	}();
}

namespace {
	// A server and one client, with the wire between them.
	struct Pair {
		ecs::Store Server{"water.server"}, Client{"water.client"};
		replication::Authority Authority;
		replication::Replica Replica;
		replication::ClientId Handle;
		uint64_t Now = 0;

		Pair() {
			for (const auto &component : replication::DefaultReplicatedComponents())
				Authority.Replicate(core::Name(component.Name), component.Detection, component.Resource);
			Handle = Authority.Admit();
		}

		void Run(int ticks) {
			for (int tick = 0; tick < ticks; tick++) {
				Authority.Publish(Server, ++Now);
				for (const auto &message : Authority.Outgoing(Handle))
					Replica.Receive(Client, message);
				const auto answer = Replica.Acknowledge();
				if (!answer.empty()) Authority.Receive(Handle, answer);
				Server.ClearChanges();
			}
		}
	};
}

TEST_CASE("a client is sent the ground of a shore, and the number of all of it", "[replication][water]") {
	Pair pair;
	const ecs::Entity ocean = pair.Server.CreateInstance(scene::WaterBodyClass(), "Ocean");
	pair.Run(24);
	REQUIRE(pair.Client.Get<scene::WaterBody>(ocean) != nullptr);
	CHECK_FALSE(pair.Client.Get<scene::WaterBody>(ocean)->ShoreWaves);

	pair.Server.GetMutable<scene::WaterBody>(ocean)->ShoreWaves = true;
	std::vector<ecs::Entity> tiles;
	for (uint8_t index = 0; index < 24; index++) {
		scene::WaterTile row;
		row.TileX = index;
		for (uint16_t &step : row.Depth)
			step = static_cast<uint16_t>(index * 997 + (&step - row.Depth));
		tiles.push_back(pair.Server.CreateInstance(scene::WaterTileClass(), "WaterTile"));
		pair.Server.SetParent(tiles.back(), ocean);
		pair.Server.Set(tiles.back(), row);
	}
	pair.Server.Set(ocean, scene::WaterShore{0x1234567890ABCDEFull});
	pair.Run(120);
	CHECK(pair.Client.Get<scene::WaterBody>(ocean)->ShoreWaves);
	REQUIRE(pair.Client.Get<scene::WaterShore>(ocean) != nullptr);
	CHECK(pair.Client.Get<scene::WaterShore>(ocean)->Ground == 0x1234567890ABCDEFull);
	for (const ecs::Entity tile : tiles) {
		const auto *sent = pair.Server.Get<scene::WaterTile>(tile),
				   *kept = pair.Client.Get<scene::WaterTile>(tile);
		REQUIRE(kept != nullptr);
		CHECK(pair.Client.ParentOf(tile) == ocean);
		CHECK(kept->TileX == sent->TileX);
		CHECK(std::ranges::equal(kept->Depth, sent->Depth));
	}
	pair.Server.Remove<scene::WaterShore>(ocean);
	pair.Run(24);
	CHECK_FALSE(pair.Client.Has<scene::WaterShore>(ocean));
}

TEST_CASE("a client sums as many waves as its server", "[replication][water]") {
	Pair pair;
	ecs::Store &server = pair.Server, &client = pair.Client;
	const ecs::Entity plain = server.CreateInstance(scene::WaterBodyClass(), "Plain");
	const ecs::Entity set = server.CreateInstance(scene::WaterBodyClass(), "Set");
	// The first count is there before the client joins, the others change under it. One of
	// them is what a new lake has, which must be told like any other.
	for (const int32_t count : {5, 16, scene::WaterWaves{}.Count, 8}) {
		server.GetMutable<scene::WaterWaves>(set)->Count = count;
		pair.Run(48);
		REQUIRE(pair.Replica.Joined());
		INFO(count << " waves");
		for (const ecs::Entity lake : {plain, set}) {
			const auto *sent = server.Get<scene::WaterWaves>(lake),
					   *kept = client.Get<scene::WaterWaves>(lake);
			REQUIRE(kept != nullptr);
			CHECK(kept->Count == sent->Count);
			CHECK(kept->Seed == sent->Seed);
		}
	}
}
