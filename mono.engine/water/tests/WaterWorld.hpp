#pragma once

// A world with gravity, physics and water, stepped as a server steps one.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/water/WaterStep.hpp>

#include <algorithm>
#include <cstddef>
#include <vector>

namespace engine::water::testing {
	inline constexpr float TICK = 1.0f / 60.0f;

	struct WaterWorld {
		ecs::Store Store{"water"};
		ecs::Scheduler Systems;
		ecs::Entity Workspace;

		WaterWorld() {
			scene::RegisterSceneClasses();
			physics::RegisterPhysicsComponents();
			RegisterWaterTypes();
			Workspace = scene::InstallServices(Store);
			physics::PreparePhysicsWorld(Store, 4.0f);
			scene::PrepareGravity(Store);
			physics::RegisterPhysicsSystems(Systems);
			scene::RegisterGravitySystem(Systems);
			RegisterWaterSystem(Systems);
		}

		// A lake whose surface at rest is at Y zero.
		ecs::Entity Lake(core::Vector3 size = {200.0f, 20.0f, 200.0f}, scene::WaterWaves waves = {}) {
			const ecs::Entity lake = Store.CreateInstance(scene::WaterBodyClass(), "Lake");
			Store.SetParent(lake, Workspace);
			Store.GetMutable<scene::WaterBody>(lake)->Size = size;
			Store.Set(lake, waves);
			return lake;
		}

		// A loose box, sized by half extents and weighed by density.
		ecs::Entity Box(core::Vector3 position, core::Vector3 half, float density) {
			const ecs::Entity part = scene::MakePart(
				Store, {.Frame = core::CFrame{position}, .Size = half * 2.0f, .Simulated = true}
			);
			Store.SetParent(part, Workspace);
			scene::PhysicsProperties properties;
			properties.Custom = true;
			properties.Density = density;
			Store.Set(part, properties);
			return part;
		}

		void Weld(ecs::Entity a, ecs::Entity b) {
			const ecs::Entity weld =
				Store.CreateInstance(ecs::Classes::Find(core::Name("WeldConstraint")), "Weld");
			Store.SetParent(weld, a);
			Store.Set(weld, scene::WeldConstraint{a, b});
		}

		void Run(float seconds) {
			const int ticks = static_cast<int>(seconds / TICK + 0.5f);
			for (int tick = 0; tick < ticks; tick++)
				Systems.Tick(Store, TICK);
		}

		core::Vector3 At(ecs::Entity part) const {
			return Store.Get<scene::Transform>(part)->Frame.Position;
		}

		core::Vector3 Up(ecs::Entity part) const {
			return Store.Get<scene::Transform>(part)->Frame.UpVector();
		}

		scene::Motion MotionOf(ecs::Entity part) const {
			const auto *motion = Store.Get<scene::Motion>(part);
			return motion == nullptr ? scene::Motion{} : *motion;
		}
	};

	// What replication does with the tiles of `body`: brings them to `copy` on `client`.
	//
	// @param skip Tiles that are held back, from the first.
	inline void SendTiles(
		const ecs::Store &server, ecs::Entity body, ecs::Store &client, ecs::Entity copy, size_t skip = 0
	) {
		std::vector<scene::WaterTile> tiles;
		server.EachChild(body, [&](ecs::Entity child) {
			if (const auto *tile = server.Get<scene::WaterTile>(child)) tiles.push_back(*tile);
		});
		tiles.erase(tiles.begin(), tiles.begin() + static_cast<std::ptrdiff_t>(std::min(skip, tiles.size())));
		std::vector<ecs::Entity> gone;
		client.EachChild(copy, [&](ecs::Entity child) {
			auto *tile = client.GetMutable<scene::WaterTile>(child);
			if (tile == nullptr) return;
			const auto found = std::ranges::find_if(tiles, [&](const scene::WaterTile &row) {
				return row.TileX == tile->TileX && row.TileZ == tile->TileZ;
			});
			if (found == tiles.end()) {
				gone.push_back(child);
				return;
			}
			*tile = *found;
			tiles.erase(found);
		});
		client.SetAdoptOnly(false);
		for (const ecs::Entity tile : gone)
			client.DestroyInstance(tile);
		for (const scene::WaterTile &row : tiles) {
			const ecs::Entity tile = client.CreateInstance(scene::WaterTileClass(), "WaterTile");
			client.SetParent(tile, copy);
			client.Set(tile, row);
		}
		client.SetAdoptOnly(true);
	}

	// Fixed ground, from its middle and its whole size.
	inline ecs::Entity Block(WaterWorld &world, core::Vector3 middle, core::Vector3 size) {
		const ecs::Entity part =
			scene::MakePart(world.Store, {.Frame = core::CFrame{middle}, .Size = size, .Simulated = false});
		world.Store.SetParent(part, world.Workspace);
		return part;
	}

	inline scene::WaterWaves Calm() {
		scene::WaterWaves waves;
		waves.Model = scene::WaterWaveModel::Calm;
		return waves;
	}
}
