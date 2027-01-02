// The ray tracing settings of Lighting on a client: the server's, until the player picks a frame.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/Defaults.hpp>
#include <engine/replication/Replica.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/PlayerGraphics.hpp>
#include <engine/scene/environment/RaytraceOptions.hpp>
#include <engine/scene/environment/RenderingFallback.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.replication.raytrace-options")
TEST_DEPENDS("engine.replication.stream")
TEST_DEPENDS("engine.scene.raytrace-options")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;
using namespace engine::scene;

TEST_CASE("a client draws with the server's ray tracing settings", "[replication][raytrace]") {
	RegisterSceneClasses();
	Store server("raytrace.server"), client("raytrace.client");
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
	const auto write = [](Store &store, Entity instance, const char *name, auto value) {
		return store.SetProperty(instance, Name(name), &value, sizeof(value));
	};
	run();
	REQUIRE(replica.Joined());
	CHECK_FALSE(RaytraceOptionsOf(client));

	// The component is new to a row that is there already, and changes after.
	REQUIRE(write(server, lighting, "RaytraceProfile", Name("Performance")));
	run();
	REQUIRE(RaytraceOptionsOf(client));
	CHECK(RaytraceProfileOf(*RaytraceOptionsOf(client)) == RaytraceProfile::Performance);
	REQUIRE(write(server, lighting, "RaytraceBounces", int32_t(6)));
	run();
	CHECK(RaytraceOptionsOf(client) == RaytraceOptionsOf(server));

	// The settings are the server's alone. What a player may choose is the frame, which goes first.
	CHECK_FALSE(write(client, lighting, "RaytraceProfile", Name("Off")));
	REQUIRE(write(client, lighting, "RenderingProfile", Name("RasterUpscaled")));
	CHECK_FALSE(RaytraceOptionsOf(client));
	REQUIRE(write(client, lighting, "RenderingProfile", Name("WorldSetting")));
	CHECK(RaytraceOptionsOf(client) == RaytraceOptionsOf(server));

	REQUIRE(write(server, lighting, "RaytraceEnabled", false));
	run();
	CHECK_FALSE(RaytraceOptionsOf(client));

	// The frame for a player without rays is the author's: it arrives, and a client cannot set it.
	REQUIRE(write(server, lighting, "RenderingFallback", Name("DefaultPBR")));
	// What the person at a machine chose stays there, and nothing the server holds reaches it.
	server.SetResource(PlayerGraphics{RayTracingChoice::PathTraced, QualityLevel::High});
	const PlayerGraphics mine{RayTracingChoice::Off, QualityLevel::Low};
	client.SetResource(mine);
	run();
	CHECK(RenderingFallbackOf(client) == Name("DefaultPBR"));
	CHECK_FALSE(write(client, lighting, "RenderingFallback", Name("RasterUpscaled")));
	CHECK(RenderingFallbackOf(client) == Name("DefaultPBR"));
	REQUIRE(client.Resource<PlayerGraphics>() != nullptr);
	CHECK(*client.Resource<PlayerGraphics>() == mine);
}
