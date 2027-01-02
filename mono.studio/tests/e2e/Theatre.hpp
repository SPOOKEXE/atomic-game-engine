#pragma once

// A demo in Studio's Play without a window: the server's world and players who come to it,
// for demos whose film each player has on a side of their own.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/game/Game.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <studio/PlayLink.hpp>
#include <vector>

namespace studio::test {
	using engine::core::Name;
	using engine::ecs::Entity;
	using engine::ecs::NULL_ENTITY;
	using engine::ecs::Store;

	// The rate at which a player's own scripts run.
	inline constexpr double RATE = 60;

	struct StagedAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		StagedAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}

		~StagedAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	// The server's world of the demo, and players who come to it.
	struct Theatre {
		StagedAssets Assets;
		engine::world::Universe Worlds;
		engine::world::WorldId Server;
		std::shared_ptr<engine::script::Runtime> Runtime;
		std::vector<std::unique_ptr<studio::PlayLink>> Players;

		double Rate;

		// @param demo  The name of its script.
		// @param setUp Called with the script's instance before it starts.
		// @param rate  Ticks a second, in all worlds. Fewer play a film in fewer steps.
		explicit Theatre(
			const std::string &demo,
			const std::function<void(Store &, Entity)> &setUp = {},
			double rate = RATE
		)
			: Rate(rate) {
			engine::parallel::Jobs::Start(2);
			engine::world::WorldSettings settings;
			settings.Name = Name(demo);
			settings.TickRate = rate;
			Server = Worlds.Create(settings);
			Worlds.Enter(Server, [&](Store &store, engine::ecs::Scheduler &systems) {
				std::string error;
				const bool mounted =
					engine::examples::MountScene(store, engine::examples::ExamplePath(demo + ".luau"), error);
				INFO(error);
				REQUIRE(mounted);
				const Entity program = store.FindFirstChild(store.FindFirstRoot("ServerScriptService"), demo);
				REQUIRE(program != NULL_ENTITY);
				if (setUp) setUp(store, program);
				engine::script::RuntimeLimits limits;
				limits.Role = {.Server = true, .Client = false, .Studio = true};
				Runtime = engine::game::StartWorldScripts(store, systems, limits, error);
				INFO(error);
				REQUIRE(Runtime != nullptr);
				REQUIRE(error.empty());
			});
		}

		~Theatre() {
			for (auto &player : Players)
				player->Stop(Worlds);
			Worlds.Enter(Server, [&](Store &) { Runtime.reset(); });
			(void)Worlds.Destroy(Server);
			engine::parallel::Jobs::Stop();
		}

		size_t Join(const char *name) {
			std::string error;
			Players.push_back(std::make_unique<studio::PlayLink>());
			const bool started = Players.back()->Start(Worlds, Server, Rate, error, name);
			INFO(error);
			REQUIRE(started);
			return Players.size() - 1;
		}

		// A tick of all, and the picture each player gets after it.
		void Frame() {
			std::vector<studio::PlayLink *> links;
			for (auto &player : Players)
				links.push_back(player.get());
			studio::PlayLink::StepMany(Worlds, links, [&](engine::world::WorldId world) {
				return world == Server ? Runtime.get() : nullptr;
			});
			const float tick = float(1.0 / Rate);
			Worlds.Tick(tick);
			for (auto &player : Players)
				Worlds.Present(player->ReplicaWorld(), tick, 1.0f);
		}

		void On(size_t player, const std::function<void(Store &)> &body) {
			REQUIRE(Players[player]->IsRunning());
			Worlds.Enter(Players[player]->ReplicaWorld(), body);
		}

		// What the server sent a player of its world, without the beats that tell the time.
		uint64_t Sent(size_t player) {
			const auto &sent = Players[player]->Report().Downstream;
			return sent.Bytes[static_cast<size_t>(engine::replication::MessageKind::SnapshotChunk)] +
				   sent.Bytes[static_cast<size_t>(engine::replication::MessageKind::Structure)] +
				   sent.Bytes[static_cast<size_t>(engine::replication::MessageKind::User)];
		}
	};

	// The parts a player's set has, or those of the whole world without a name.
	inline size_t PartsIn(Store &store, std::string_view set = {}) {
		const engine::ecs::ClassId part = engine::ecs::Classes::Find(Name("BasePart"));
		const Entity workspace = engine::scene::WorkspaceOf(store);
		const Entity root = set.empty() ? workspace : store.FindFirstChild(workspace, set);
		size_t parts = 0;
		if (root != NULL_ENTITY)
			store.EachDescendant(root, [&](Entity entity) { parts += store.IsA(entity, part) ? 1 : 0; });
		return parts;
	}
}
