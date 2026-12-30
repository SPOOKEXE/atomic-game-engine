// The islands, roads and pads of a world on a client: only their numbers are sent, and both
// machines make the same ground of them.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/Defaults.hpp>
#include <engine/replication/Replica.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainIsles.hpp>
#include <engine/scene/terrain/TerrainWorks.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.replication.ground")
TEST_DEPENDS("engine.replication.stream")
TEST_DEPENDS("engine.scene.terrainisles")
TEST_DEPENDS("engine.scene.terrainworks")

using namespace engine;

namespace {
	// The immutable host policy may first be consumed by another suite.
	[[maybe_unused]] const bool GROUND_REGISTERED = [] {
		scene::RegisterSceneClasses();
		return true;
	}();
}

namespace {
	// A server and one client, with the wire between them.
	struct Pair {
		ecs::Store Server{"ground.server"}, Client{"ground.client"};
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

TEST_CASE("a client has the islands, roads and pads of its server", "[replication][terrain]") {
	Pair pair;
	ecs::Store &server = pair.Server, &client = pair.Client;
	(void)scene::InstallServices(server);
	const ecs::Entity terrain = scene::TerrainInstanceOf(server);
	{
		scene::Terrain &recipe = *server.GetMutable<scene::Terrain>(terrain);
		recipe.Generator = core::Name("Isles");
		recipe.Enabled = true;
		server.GetMutable<scene::SmoothTerrain>(terrain)->Smooth = true;
	}
	const auto put = [&](const char *name) {
		const ecs::Entity made = server.CreateInstance(ecs::Classes::Find(core::Name(name)), name);
		server.SetParent(made, terrain);
		return made;
	};
	// The second one is made first, so the two machines may well list them in another order.
	for (const float x : {520.0f, 0.0f}) {
		scene::TerrainIsland island;
		island.Position.X = x;
		island.Radius = 300.0f;
		island.Height = 60.0f;
		island.Seed = 0xfedcba98u;
		server.Set(put("TerrainIsland"), island);
	}
	const ecs::Entity road = put("TerrainRoad"), pad = put("TerrainPad");
	server.GetMutable<scene::TerrainRoad>(road)->Points = {{-120.0f, 0.0f}, {0.0f, 40.0f}, {90.0f, -30.0f}};
	server.GetMutable<scene::TerrainPad>(pad)->Position = {10.0f, 0.0f, 80.0f};

	const auto same = [&] {
		const scene::TerrainSnapshot here = scene::TerrainSnapshotOf(server),
									 there = scene::TerrainSnapshotOf(client);
		REQUIRE(here.Isles != nullptr);
		REQUIRE(there.Isles != nullptr);
		CHECK(here.Recipe == there.Recipe);
		REQUIRE(there.Works != nullptr);
		size_t apart = 0;
		for (double x = -300.0; x < 800.0; x += 17.0)
			for (double z = -300.0; z < 300.0; z += 17.0) {
				const float land = here.LandAt(x, z);
				apart += land != there.LandAt(x, z) ||
								 here.Works->Shape(x, z, land) != there.Works->Shape(x, z, land)
							 ? 1
							 : 0;
			}
		CHECK(apart == 0);
		return there.Recipe;
	};
	pair.Run(120);
	REQUIRE(pair.Replica.Joined());
	const uint64_t first = same();

	// One point of the road moves while the client is there.
	server.GetMutable<scene::TerrainRoad>(road)->Points[1].Y = 55.0f;
	pair.Run(60);
	REQUIRE(client.Get<scene::TerrainRoad>(road) != nullptr);
	CHECK(client.Get<scene::TerrainRoad>(road)->Points == server.Get<scene::TerrainRoad>(road)->Points);
	CHECK(same() != first);
	server.DestroyInstance(pad);
	pair.Run(60);
	CHECK_FALSE(client.Alive(pad));
	(void)same();
}
