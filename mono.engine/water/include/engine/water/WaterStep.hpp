#pragma once

// The water step: levels, then the push on every body in the water.
//
// The authority moves levels and pushes bodies, once a tick and before the
// physics step, where gravity acts. A replica is told both, so it only notes
// what is in the water, which is what its picture and its scripts ask about.
//
// @tier L9 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/water/WaterField.hpp>

#include <cstdint>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::scene {
	class RiverNetwork;
}

namespace engine::ecs {
	class Scheduler;
	class Store;
}

namespace engine::water {
	struct ChannelCutting;

	// The system that runs `StepWater`.
	inline constexpr std::string_view WATER_SYSTEM = "water.step";

	// A part that is in the water, or was when it fell asleep.
	struct WetBody {
		ecs::Entity Part;
		ecs::Entity Body;
		// Where the part crosses the surface, or its middle when it is under.
		core::Vector3 Position;
		core::Vector3 Velocity;
		// Metres from its middle to its sides, level.
		float Radius = 0.0f;
		// Share of its volume under water, 0 to 1, and the cubic metres it pushes
		// aside there.
		//@{
		float Submerged = 0.0f;
		float Displaced = 0.0f;
		//@}
		// World Y of the surface over it when it was last looked at.
		float SurfaceY = 0.0f;
		// Metres per second it met the surface at, on the tick it did; else zero.
		float Impact = 0.0f;
		// Seconds it has been still on still water.
		float StillSeconds = 0.0f;
	};

	// What the last step found. Local to each machine: saved empty and never sent.
	struct WaterState {
		// In entity order.
		std::vector<WetBody> Wet;
		// The field the step asked, for whoever asks again this tick.
		WaterField Field;
		// The channels of every river of the last compile, in entity order.
		std::vector<std::pair<ecs::Entity, std::shared_ptr<const RiverChannels>>> Rivers;
		// The channels of the ground's own rivers, and what they were made from.
		//@{
		std::shared_ptr<const scene::RiverNetwork> Ground;
		std::shared_ptr<const RiverChannels> GroundRivers;
		//@}
		// The next ones of these while they are made, or null.
		std::shared_ptr<ChannelCutting> Cutting;
		uint64_t Tick = 0;
		bool Ready = false;
	};

	// Registers `water.State`. Call it with the other component registrations,
	// before `ecs::Components::Seal`. Idempotent.
	void RegisterWaterTypes();

	// The world's water this tick: the step's own field when it has run, else a
	// fresh one.
	[[nodiscard]] const WaterField &CurrentWater(ecs::Store &store);

	// What the last step found, or null in a world that has never asked for its water.
	[[nodiscard]] const WaterState *WaterStateOf(const ecs::Store &store);

	// What `part` was found to be doing in the water, or null when it is dry or
	// the step has not run.
	[[nodiscard]] const WetBody *WetBodyOf(const ecs::Store &store, ecs::Entity part);

	// Pours `cubicMetres` into a body at `place`, or takes them out below zero. A
	// lake rises at once by its share, between its `WaterBalance` levels when that
	// is `Dynamic`. A simulated body takes it in over `radius` metres from the next
	// tick on, and cannot give more than it has.
	//
	// @return False on a replica, for an ocean, for anything that is not enabled
	//         water, and where a simulated body has no room for the pour.
	bool AddWater(
		ecs::Store &store, ecs::Entity body, float cubicMetres, const core::Vector3 &place, float radius
	);

	// Runs one tick: pushes what is in the water, then moves each level by the
	// tick's rain, inflow and evaporation, which the next tick reads.
	void StepWater(ecs::Store &store);

	// Adds `StepWater` to a world, after `scene.gravity`.
	void RegisterWaterSystem(ecs::Scheduler &scheduler);
}
