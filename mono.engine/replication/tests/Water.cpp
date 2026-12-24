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

TEST_CASE("a client sums as many waves as its server", "[replication][water]") {
	ecs::Store server{"water.server"}, client{"water.client"};
	replication::Authority authority;
	replication::Replica replica;
	for (const auto &component : replication::DefaultReplicatedComponents())
		authority.Replicate(core::Name(component.Name), component.Detection, component.Resource);
	const replication::ClientId handle = authority.Admit();
	const ecs::Entity plain = server.CreateInstance(scene::WaterBodyClass(), "Plain");
	const ecs::Entity set = server.CreateInstance(scene::WaterBodyClass(), "Set");
	uint64_t now = 0;
	// The first count is there before the client joins, the others change under it. One of
	// them is what a new lake has, which must be told like any other.
	for (const int32_t count : {5, 16, scene::WaterWaves{}.Count, 8}) {
		server.GetMutable<scene::WaterWaves>(set)->Count = count;
		for (int tick = 0; tick < 48; tick++) {
			authority.Publish(server, ++now);
			for (const auto &message : authority.Outgoing(handle))
				replica.Receive(client, message);
			const auto answer = replica.Acknowledge();
			if (!answer.empty()) authority.Receive(handle, answer);
			server.ClearChanges();
		}
		REQUIRE(replica.Joined());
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
