// The upscaling of Lighting on a client: the server's, until a script of the player's says otherwise.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/Defaults.hpp>
#include <engine/replication/Replica.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/UpscaleOptions.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.replication.upscale-options")
TEST_DEPENDS("engine.replication.stream")
TEST_DEPENDS("engine.scene.upscale-options")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;
using namespace engine::scene;

TEST_CASE("a client upscales as the server says until its player chooses", "[replication][upscale]") {
	RegisterSceneClasses();
	Store server("upscale.server"), client("upscale.client");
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
	const auto write = [&](Store &store, const char *name, auto value) {
		return store.SetProperty(lighting, Name(name), &value, sizeof(value));
	};
	run();
	REQUIRE(replica.Joined());
	CHECK_FALSE(UpscaleOptionsOf(client));

	REQUIRE(write(server, "Upscaler", Name("FSR2")));
	REQUIRE(write(server, "UpscaleTargetLines", int32_t(1440)));
	run();
	REQUIRE(UpscaleOptionsOf(client));
	CHECK(UpscaleOptionsOf(client) == UpscaleOptionsOf(server));

	// The player's own starts from the server's and stays when that changes.
	REQUIRE(write(client, "Upscaler", Name("Temporal")));
	CHECK(UpscaleOptionsOf(client)->Method == Upscaler::Temporal);
	CHECK(UpscaleOptionsOf(client)->TargetLines == 1440);
	CHECK(client.Get<UpscaleOptions>(lighting)->Method == Upscaler::FSR2);
	REQUIRE(write(server, "Upscaler", Name("FSR1")));
	run();
	CHECK(UpscaleOptionsOf(client)->Method == Upscaler::Temporal);
	CHECK(UpscaleOptionsOf(server)->Method == Upscaler::FSR1);

	// `Default` leaves it to the frame here, whatever the server says.
	REQUIRE(write(client, "Upscaler", Name("Default")));
	CHECK_FALSE(UpscaleOptionsOf(client));
	// And what the server says already is no choice of the player's.
	REQUIRE(write(client, "Upscaler", Name("FSR1")));
	CHECK(client.Resource<LocalUpscaleOptions>() == nullptr);
	CHECK(UpscaleOptionsOf(client) == UpscaleOptionsOf(server));
}
