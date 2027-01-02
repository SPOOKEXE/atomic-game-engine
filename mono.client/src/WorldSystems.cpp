#include "WorldSystems.hpp"

#include <engine/deform/ClothSystem.hpp>
#include <engine/deform/SoftBodySystem.hpp>
#include <engine/deform/StrandSystem.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/PhysicalParticles.hpp>
#include <engine/game/WeatherGround.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/environment/FallHeight.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/vegetation/Streaming.hpp>
#include <engine/water/WaterStep.hpp>
#include <engine/weather/Clock.hpp>

#include <memory>

namespace client {
	void InstallClientWorldSystems(
		engine::ecs::Store &store,
		engine::ecs::Scheduler &systems,
		std::optional<double> initialPhysicsTickRate
	) {
		if (engine::physics::PhysicsClockOf(store) == nullptr) {
			engine::physics::PreparePhysicsWorld(store);
			if (initialPhysicsTickRate) {
				engine::physics::SetPhysicsTickRate(store, *initialPhysicsTickRate);
			}
		}
		engine::physics::RegisterPhysicsSystems(systems);
		engine::scene::PrepareGravity(store);
		engine::scene::RegisterGravitySystem(systems);
		engine::scene::RegisterFallHeightSystem(systems);
		engine::water::RegisterWaterSystem(systems);
		// Presenting: lattices write their meshes for drawing.
		engine::deform::RegisterClothSystem(systems, true);
		engine::deform::RegisterSoftBodySystem(systems, true);
		engine::deform::RegisterStrandSystem(systems, true);
		engine::scene::RegisterOwnershipSystem(systems);
		const auto files = std::make_shared<engine::world::CellSpill>();
		engine::scene::RegisterCellSimulationSystem(systems, {.Viewed = true, .Spill = files});
		engine::scene::RegisterTerrainSystem(systems, files);
		engine::vegetation::RegisterVegetationSystem(systems, engine::vegetation::VegetationRole::Presented);
		engine::weather::RegisterWeatherClockSystem(systems);
		engine::game::RegisterWeatherGroundSystem(systems);
		engine::game::RegisterPhysicalParticleSystem(systems);
	}
}
