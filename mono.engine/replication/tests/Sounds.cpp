// Where a sound is in its clip, on a client: worked out from the message that
// started it, so playing costs the wire nothing and a late joiner is in step.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/Defaults.hpp>
#include <engine/replication/Replica.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Sounds.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.replication.sounds")
TEST_DEPENDS("engine.replication.stream")
TEST_DEPENDS("engine.scene.sound")

using Catch::Approx;
using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;

namespace sound_replication_test {
	[[maybe_unused]] const bool SceneRegistered = [] {
		engine::scene::RegisterSceneClasses();
		return true;
	}();

	template <class T> bool Write(Store &store, Entity instance, const char *property, const T &value) {
		return store.SetProperty(instance, Name(property), &value, sizeof(T));
	}

	constexpr float TICK = 1.0f / 60.0f;

	struct Client {
		explicit Client(const std::string &name, engine::replication::ClientId handle)
			: World(name), Handle(handle) {}
		Store World;
		engine::replication::Replica Replica;
		engine::replication::ClientId Handle;
		size_t Bytes = 0;
	};

	// A server with one 5 second track and any number of clients.
	struct Server {
		Store World{"sounds.server"};
		engine::replication::Authority Authority;
		std::vector<std::unique_ptr<Client>> Clients;
		engine::scene::SoundLengths Lengths;
		Entity Track;

		Server() {
			for (const auto &component : engine::replication::DefaultReplicatedComponents())
				Authority.Replicate(Name(component.Name), component.Detection, component.Resource);
			engine::scene::RecordSoundLength(Lengths, Name("audio/track.wav"), 5.0);
			engine::scene::PublishSoundLengths(World, Lengths);
			Track = World.CreateInstance(engine::ecs::Classes::Find(Name("Sound")), "Track");
			REQUIRE(Write(World, Track, "SoundId", Name("audio/track.wav")));
			REQUIRE(Write(World, Track, "Looped", true));
		}

		Client &Join() {
			Clients.push_back(
				std::make_unique<Client>("sounds.client." + std::to_string(Clients.size()), Authority.Admit())
			);
			engine::scene::PublishSoundLengths(Clients.back()->World, Lengths);
			return *Clients.back();
		}

		void Run(int ticks) {
			for (int tick = 0; tick < ticks; tick++) {
				World.AdvanceTick(TICK);
				engine::scene::AdvanceSounds(World);
				Authority.Publish(World, World.Time().Tick);
				for (const auto &client : Clients) {
					client->World.AdvanceTick(TICK);
					for (const auto &message : Authority.Outgoing(client->Handle)) {
						client->Bytes += message.size();
						client->Replica.Receive(client->World, message);
					}
					if (client->Replica.Joined()) client->World.SetAdoptOnly(true);
					const auto answer = client->Replica.Acknowledge();
					if (!answer.empty()) Authority.Receive(client->Handle, answer);
					engine::scene::AdvanceSounds(client->World);
				}
				World.ClearChanges();
			}
		}
	};
}

TEST_CASE("a late joiner hears a looping track where everyone else does", "[replication][sound]") {
	sound_replication_test::Server server;
	auto &first = server.Join();
	server.Run(60);
	REQUIRE(first.Replica.Joined());
	REQUIRE(engine::scene::PlaySound(server.World, server.Track));
	server.Run(60);

	// Two whole loops and a half, joined in the middle of it.
	server.Run(690);
	auto &late = server.Join();
	server.Run(60);
	REQUIRE(late.Replica.Joined());

	const double here = engine::scene::SoundPosition(server.World, server.Track);
	CHECK(here == Approx(810.0 / 60.0 - 10.0).margin(0.04));
	for (const auto *client : {&first, &late}) {
		CHECK(engine::scene::SoundPosition(client->World, server.Track) == Approx(here).margin(0.04));
	}

	// A seek reaches both.
	REQUIRE(engine::scene::SeekSound(server.World, server.Track, 4.0));
	server.Run(12);
	for (const auto *client : {&first, &late})
		CHECK(engine::scene::SoundPosition(client->World, server.Track) == Approx(4.2).margin(0.04));
}

TEST_CASE("a playing sound sends nothing while it plays", "[replication][sound]") {
	const auto quiet = [](bool playing) {
		sound_replication_test::Server server;
		auto &client = server.Join();
		if (playing) REQUIRE(engine::scene::PlaySound(server.World, server.Track));
		server.Run(60);
		REQUIRE(client.Replica.Joined());
		const size_t before = client.Bytes;
		// Long enough to loop.
		server.Run(400);
		return client.Bytes - before;
	};
	CHECK(quiet(true) == quiet(false));
}

TEST_CASE("sounds under SoundService reach clients with their groups", "[replication][sound][services]") {
	sound_replication_test::Server server;
	engine::scene::InstallServices(server.World);
	const Entity service = engine::scene::SoundServiceOf(server.World);
	const auto make = [&](const char *kind, const char *name, Entity parent) {
		const Entity made = server.World.CreateInstance(engine::ecs::Classes::Find(Name(kind)), name);
		REQUIRE(server.World.SetParent(made, parent));
		return made;
	};
	const Entity group = make("SoundGroup", "Music", service);
	const Entity folder = make("Folder", "Themes", service);
	REQUIRE(server.World.SetParent(server.Track, folder));
	REQUIRE(sound_replication_test::Write(server.World, server.Track, "SoundGroup", group));

	auto &client = server.Join();
	server.Run(60);
	REQUIRE(client.Replica.Joined());
	CHECK(engine::scene::SoundServiceOf(client.World) == service);
	CHECK(client.World.ParentOf(group) == service);
	CHECK(client.World.ParentOf(folder) == service);
	CHECK(client.World.ParentOf(server.Track) == folder);
	const auto *sound = client.World.Get<engine::scene::Sound>(server.Track);
	REQUIRE(sound != nullptr);
	CHECK(sound->Group == group);

	// One added after the join crosses too.
	const Entity late = make("Sound", "Late", service);
	server.Run(60);
	CHECK(client.World.FindFirstChild(service, "Late") == late);
}
