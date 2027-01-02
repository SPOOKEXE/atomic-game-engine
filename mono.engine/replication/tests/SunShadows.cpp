// The sun's colour and shade on `Lighting`, as a client gets them from its server.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/Defaults.hpp>
#include <engine/replication/Replica.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.replication.sun-shadows")
TEST_DEPENDS("engine.replication.stream")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;
using namespace engine::scene;

TEST_CASE("a client's sun has the colour and the shade of the server's", "[replication][lighting]") {
	RegisterSceneClasses();
	Store server("sun.server"), client("sun.client");
	InstallServices(server);
	const Entity lighting = ServiceOf(server, engine::ecs::Classes::Find(Name("Lighting")));
	engine::replication::Authority authority;
	for (const auto &component : engine::replication::DefaultReplicatedComponents())
		authority.Replicate(Name(component.Name), component.Detection, component.Resource);
	const auto handle = authority.Admit();
	engine::replication::Replica replica;
	const auto run = [&] {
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
	};
	const auto write = [&](const char *name, auto value) {
		return server.SetProperty(lighting, Name(name), &value, sizeof(value));
	};
	run();
	REQUIRE(replica.Joined());
	CHECK(LightingOf(client).SunShadows == SunShadowSettings{});

	REQUIRE(write("ContactShadowLength", 0.4f));
	REQUIRE(write("MicroShadows", 0.7f));
	REQUIRE(write("ShadowDistance", 2500.0f));
	REQUIRE(write("FineShadowDistance", 12.0f));
	REQUIRE(write("Brightness", 2.0f));
	REQUIRE(write("SunColor", engine::core::Color3{1.0f, 0.8f, 0.5f}));
	run();
	CHECK(LightingOf(client).SunShadows == SunShadowSettings{0.4f, 0.7f, 2500.0f, 12.0f});
	const auto sun = LightingOf(client).Direct;
	CHECK(sun.R > 0.0f);
	CHECK(sun == LightingOf(server).Direct);
	CHECK(sun.B == sun.R * 0.5f);
}
