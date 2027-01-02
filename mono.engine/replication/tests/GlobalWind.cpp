// The wind of `Workspace` on a client: the server's, also for one that joins later.

#include <engine/core/Name.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/Defaults.hpp>
#include <engine/replication/Replica.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/GlobalWind.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.replication.global-wind")
TEST_DEPENDS("engine.replication.stream")
TEST_DEPENDS("engine.scene.global-wind")

using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Store;
using namespace engine::scene;

TEST_CASE("every client feels the wind the server sets", "[replication][wind]") {
	RegisterSceneClasses();
	Store server("wind.server"), early("wind.early"), late("wind.late");
	InstallServices(server);
	engine::replication::Authority authority;
	for (const auto &component : engine::replication::DefaultReplicatedComponents())
		authority.Replicate(Name(component.Name), component.Detection, component.Resource);
	const auto run = [&](Store &client, engine::replication::Replica &replica, auto handle) {
		for (int tick = 0; tick < 30; tick++) {
			server.AdvanceTick(1.0f / 60.0f);
			authority.Publish(server, server.Time().Tick);
			client.AdvanceTick(1.0f / 60.0f);
			for (const auto &message : authority.Outgoing(handle))
				replica.Receive(client, message);
			if (replica.Joined()) client.SetAdoptOnly(true);
			if (const auto answer = replica.Acknowledge(); !answer.empty()) authority.Receive(handle, answer);
			server.ClearChanges();
		}
		REQUIRE(replica.Joined());
	};
	const auto write = [](Store &store, const char *name, auto value) {
		return store.SetProperty(WorkspaceOf(store), Name(name), &value, sizeof(value));
	};
	engine::replication::Replica first, second;
	const auto firstHandle = authority.Admit();
	run(early, first, firstHandle);
	CHECK(GlobalWindOf(early) == GlobalWind{});

	// Set while somebody plays, and changed after.
	REQUIRE(write(server, "WindFromWeather", false));
	run(early, first, firstHandle);
	CHECK(GlobalWindOf(early) == GlobalWind{{}, 0});
	REQUIRE(write(server, "GlobalWind", Vector3{0.0f, 0.0f, 7.0f}));
	run(early, first, firstHandle);
	const GlobalWind set{{0.0f, 0.0f, 7.0f}, 0};
	CHECK(GlobalWindOf(early) == set);
	run(late, second, authority.Admit());
	CHECK(GlobalWindOf(late) == set);

	// The world's wind is the server's to set.
	CHECK_FALSE(write(early, "WindFromWeather", true));
	CHECK(GlobalWindOf(early) == set);
}
