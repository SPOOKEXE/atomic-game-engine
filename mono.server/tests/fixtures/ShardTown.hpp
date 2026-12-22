#pragma once

// A saved town for the tests of split worlds, hosts for its shards, and a player
// that goes where a server sends it.

#include <engine/assets/Signature.hpp>
#include <engine/core/Clock.hpp>
#include <engine/core/Paths.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/Play.hpp>
#include <engine/game/PortalSession.hpp>
#include <engine/net/Transport.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/replication/Connector.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <server/Server.hpp>
#include <string>
#include <thread>
#include <vector>

namespace shard_town {
	using engine::core::Name;
	using engine::core::Vector3;
	using engine::ecs::Entity;
	using engine::ecs::Store;

	inline const std::string KEY(64, 'c');

	inline std::filesystem::path ServerProgram() {
		return engine::core::Paths::Base().parent_path() / "server" / engine::core::Paths::Program("server");
	}

	template <class T> void Put(Store &store, Entity row, std::string_view property, const T &value) {
		REQUIRE(store.SetProperty(row, Name(property), &value, sizeof(T)));
	}

	inline Entity Make(Store &store, std::string_view kind, std::string_view name, Entity parent) {
		const Entity made = store.CreateInstance(engine::ecs::Classes::Find(Name(kind)), name);
		REQUIRE(store.SetParent(made, parent));
		return made;
	}

	inline Entity
	Block(Store &store, std::string_view name, Entity parent, Vector3 at, Vector3 size, bool anchored = true) {
		const Entity part = Make(store, "Part", name, parent);
		Put(store, part, "Size", size);
		Put(store, part, "Position", at);
		Put(store, part, "Anchored", anchored);
		return part;
	}

	// One script asset under `parent`, of class `kind`.
	inline Entity Script(
		Store &store, Entity parent, const char *path, const char *source, std::string_view kind = "Script"
	) {
		const Name at(path);
		const Entity row = Make(store, kind, "run", parent);
		Put(store, row, "Source", at);
		engine::script::SourceCache cache;
		if (const auto *held = store.Resource<engine::script::SourceCache>()) cache = *held;
		cache.Set(at, source);
		store.SetResource(cache);
		return row;
	}

	// Saves a game with the world `Town`: cells of twenty metres and what `fill` puts
	// in its workspace. With `lobby` a world of that name runs this script beside it.
	inline std::filesystem::path SaveTown(
		const char *file,
		const std::function<void(Store &store, Entity workspace)> &fill,
		const char *lobby = nullptr
	) {
		using namespace engine;
		scene::RegisterSceneClasses();
		(void)script::ScriptClass();
		world::Universe authored;
		if (lobby != nullptr)
			authored.Enter(authored.Create({.Name = Name("lobby")}), [&](Store &store) {
				(void)Script(store, scene::InstallServices(store), "lobby.luau", lobby);
			});
		authored.Enter(authored.Create({.Name = Name("Town")}), [&](Store &store) {
			const Entity workspace = scene::InstallServices(store);
			const Entity streaming = scene::WorldStreamingServiceOf(store);
			Put(store, streaming, "CellSize", Vector3{20.0f, 20.0f, 20.0f});
			Put(store, streaming, "Enabled", true);
			fill(store, workspace);
		});
		const auto path = std::filesystem::temp_directory_path() / file;
		std::string error;
		REQUIRE(game::SaveGame(authored, Name("town"), path, error));
		return path;
	}

	// Starts a host process that joins `driver` and may take one shard of `game`.
	inline void Join(
		engine::parallel::Process &host,
		const server::Server &driver,
		const char *name,
		const std::filesystem::path &game,
		bool listens = false,
		const char *split = "Town=x:0"
	) {
		std::vector<std::string> arguments{
			"--join",
			"127.0.0.1:" + std::to_string(driver.AcceptingHostsOn()),
			"--host",
			name,
			"--host-key",
			KEY,
			"--game",
			game.string(),
			"--split-world",
			split,
			"--worlds-per-host",
			"1",
		};
		if (listens) arguments.insert(arguments.end(), {"--listen", "--listen-port", "0"});
		REQUIRE(host.Start(ServerProgram(), arguments));
	}

	inline server::Options TownOptions(const std::filesystem::path &game) {
		server::Options options;
		options.GamePath = game.string();
		options.SplitWorld = "Town=x:0";
		options.AcceptHostsPort = 0;
		options.HostKey = KEY;
		options.CheckpointSeconds = 0.25;
		options.MaximumTicks = 1;
		options.Unpaced = true;
		return options;
	}

	// A client with no engine behind it: one connection, one replica, and the habit
	// of dialling whichever server it is sent to. When its server is gone it goes
	// back to the first one and asks for a new player.
	class Player {
	  public:
		explicit Player(uint16_t home, uint8_t seed = 53) : Home(home) {
			std::array<std::byte, engine::assets::SigningKey::SEED_BYTES> bytes{};
			bytes.fill(std::byte{seed});
			Identity = engine::assets::SigningKey::FromSeed(bytes);
			REQUIRE(Identity);
			Dial(Home, {}, {});
		}

		void Poll() {
			const double now = engine::core::Clock::Seconds();
			Link->Poll(*Replica, now);
			Link->Advance(now);
			if (Link->Admitted() && !Asked) {
				engine::game::PortalSessionMessage fresh;
				fresh.Attempt = 1;
				Asked = Link->SendUser(
					Token.empty() ? engine::game::EncodePortalSession(fresh)
								  : engine::game::EncodeTeleportClaim({Token}),
					now
				);
			}
			if (Refused || (Link->Admitted() && !Link->Live())) {
				Lost++;
				Dial(Home, {}, {});
				return;
			}
			if (!Sent) return;
			const engine::game::TeleportHandoff to = *std::exchange(Sent, std::nullopt);
			Dial(to.Port, to.Identity, to.Token);
		}

		// Whether it stands in the world on the server it came to last.
		bool Stands() const {
			return Self != engine::ecs::NULL_ENTITY && Replica->Alive(Self) &&
				   engine::scene::CharacterOf(*Replica, Self) != engine::ecs::NULL_ENTITY;
		}

		// How many times the replica has an instance of this name in the workspace.
		size_t Count(std::string_view name) const {
			size_t count = 0;
			Replica->EachDescendant(engine::scene::WorkspaceOf(*Replica), [&](Entity row) {
				count += Replica->InstanceNameOf(row).Text() == name ? 1 : 0;
			});
			return count;
		}

		engine::ecs::AttributeValue Attribute(std::string_view part, std::string_view name) const {
			engine::ecs::AttributeValue value;
			const Entity row = Replica->FindFirstChild(engine::scene::WorkspaceOf(*Replica), part);
			if (row != engine::ecs::NULL_ENTITY)
				(void)engine::ecs::GetAttribute(*Replica, row, Name(name), value);
			return value;
		}

		// The port of the server it is on, the world that server said it is, and
		// how many servers were lost under it.
		uint16_t Port = 0;
		std::string World;
		int Lost = 0;
		Entity Self;
		std::unique_ptr<engine::replication::Connector> Link;
		std::unique_ptr<Store> Replica;

	  private:
		void Dial(uint16_t port, std::optional<engine::assets::PublicKey> pinned, std::string token) {
			Link.reset();
			Socket = engine::net::MakeUdpTransport(0);
			REQUIRE(Socket);
			Replica = std::make_unique<Store>("player-replica");
			Port = port;
			Token = std::move(token);
			Self = {};
			World.clear();
			Asked = false;
			Refused = false;
			Sent.reset();
			engine::replication::ConnectorSettings settings;
			settings.ClientIdentity = &*Identity;
			settings.ServerIdentity = pinned;
			Link = std::make_unique<engine::replication::Connector>(
				*Socket, engine::net::Endpoint::LoopbackIPv4(port), engine::core::Clock::Seconds(), settings
			);
			Link->OnUserMessage([this](std::span<const std::byte> bytes) {
				engine::game::PortalSessionMessage message;
				engine::game::TeleportHandoff handoff;
				if (engine::game::DecodePortalSession(bytes, message)) {
					Refused = message.Kind == engine::game::PortalSessionKind::Refused;
					if (Refused) return;
					Self = message.Player;
					World = message.World;
				}
				if (engine::game::DecodeTeleportHandoff(bytes, handoff)) Sent = handoff;
			});
		}

		uint16_t Home = 0;
		std::optional<engine::assets::SigningKey> Identity;
		std::unique_ptr<engine::net::Transport> Socket;
		std::string Token;
		bool Asked = false;
		bool Refused = false;
		std::optional<engine::game::TeleportHandoff> Sent;
	};

	// Runs a driver and its players until something is so.
	inline bool Until(
		server::Server &driver,
		std::vector<Player *> players,
		const std::function<bool()> &so,
		int seconds = 40
	) {
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
		while (!so()) {
			if (std::chrono::steady_clock::now() >= deadline) return false;
			for (Player *player : players)
				player->Poll();
			(void)driver.Run();
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		return true;
	}
}
