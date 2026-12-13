#pragma once

// The small streamed world the cell suites share.

#include <engine/assets/CellBundle.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/CellBake.hpp>
#include <engine/game/Game.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>

namespace celltest {

	// Authors instances in one store, ten-metre cells.
	struct CellAuthor {
		engine::ecs::Store &World;
		engine::ecs::Entity Workspace;
		engine::ecs::Entity Near;

		explicit CellAuthor(engine::ecs::Store &store) : World(store) {
			engine::game::RegisterGameClasses();
			Workspace = engine::scene::InstallServices(World);
			const engine::ecs::Entity service = engine::scene::WorldStreamingServiceOf(World);
			REQUIRE(Set(service, "CellSize", engine::core::Vector3{10.0f, 10.0f, 10.0f}));
			REQUIRE(Set(service, "Enabled", true));
		}

		template <class T> bool Set(engine::ecs::Entity instance, std::string_view property, const T &value) {
			return World.SetProperty(instance, engine::core::Name(property), &value, sizeof(T));
		}
		engine::ecs::Entity Make(std::string_view klass, std::string_view name, engine::ecs::Entity parent) {
			const engine::ecs::Entity made =
				World.CreateInstance(engine::ecs::Classes::Find(engine::core::Name(klass)), name);
			REQUIRE(made != engine::ecs::NULL_ENTITY);
			REQUIRE(World.SetParent(made, parent));
			return made;
		}
		engine::ecs::Entity Part(
			std::string_view name,
			engine::ecs::Entity parent,
			engine::core::Vector3 at,
			engine::core::Vector3 half = {0.5f, 0.5f, 0.5f},
			std::string_view klass = "Part"
		) {
			const engine::ecs::Entity part = Make(klass, name, parent);
			World.GetMutable<engine::scene::Transform>(part)->Frame.Position = at;
			World.GetMutable<engine::scene::Bounds>(part)->HalfExtent = half;
			return part;
		}

		// Three cells, one always-loaded folder, and a reference each way across
		// a cell's edge.
		void Populate() {
			const engine::ecs::Entity house = Make("Model", "House", Workspace);
			(void)Part("Wall", house, {-5.0f, 5.0f, 5.0f});
			const engine::ecs::Entity sky = Make("Folder", "Global", Workspace);
			REQUIRE(Set(sky, "StreamingMode", engine::core::Name("AlwaysLoaded")));
			(void)Part("Sun", sky, {5.0f, 5.0f, 5.0f});
			Near = Part("Near", Workspace, {5.0f, 5.0f, 5.0f});
			const engine::ecs::Entity rock =
				Part("Rock", Workspace, {25.0f, 5.0f, 5.0f}, {8.0f, 1.0f, 1.0f}, "MeshPart");
			REQUIRE(Set(rock, "MeshId", engine::core::Name("props/rock.amesh")));
			const engine::ecs::Entity hut = Make("Model", "Hut", Workspace);
			(void)Part("Floor", hut, {3.0f, 5.0f, 5.0f});
			const engine::ecs::Entity pointer = Make("ObjectValue", "Pointer", sky);
			const engine::ecs::Entity target = Make("ObjectValue", "Target", house);
			REQUIRE(World.RestoreReference(target, engine::core::Name("Value"), Near));
			REQUIRE(World.RestoreReference(pointer, engine::core::Name("Value"), Near));
		}
	};

	// The same world in a store of its own.
	struct CellWorld : private engine::ecs::Store, CellAuthor {
		CellWorld() : engine::ecs::Store("Town"), CellAuthor(static_cast<engine::ecs::Store &>(*this)) {}

		using CellAuthor::Set;

		static void Fill(engine::ecs::Store &store) {
			CellAuthor author(store);
			author.Populate();
		}
	};
}
