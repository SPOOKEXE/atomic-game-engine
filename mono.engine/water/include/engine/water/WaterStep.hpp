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
#include <engine/world/WorldOrigin.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::scene {
	class RiverNetwork;
	class TerrainVolume;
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

	// Something that fell into the water. Its foam is a function of the water clock alone, so
	// everybody who saw it fall sees the same at one server time, however many frames they draw.
	struct WaterSplash {
		// Where the surface was met, in the world, whatever its zero is later.
		world::WorldPoint Place;
		// Metres from the middle to the ring at the start.
		float Radius = 0.0f;
		// Metres per second it met the surface at.
		float Speed = 0.0f;
		// `WaterSeconds` when it did.
		double Seconds = 0.0;
	};

	// A splash at one moment.
	struct SplashRing {
		float Radius = 0.0f;
		// Of `WaterSplash::Speed`. Zero before it and once it is over.
		float Speed = 0.0f;
	};

	// Splashes a world keeps, the last ones.
	inline constexpr size_t MAX_WATER_SPLASHES = 16;

	// The ring of a splash at `seconds` of the water clock. The same on every machine.
	[[nodiscard]] SplashRing SplashAt(const WaterSplash &splash, double seconds);

	// What the last step found. Local to each machine: saved empty and never sent.
	struct WaterState {
		// In entity order.
		std::vector<WetBody> Wet;
		// Those that may still be seen, the oldest first.
		std::vector<WaterSplash> Splashes;
		// Seconds the authority's clock is ahead of a replica's own, evened out, once there was
		// word of it. See `WaterSeconds`.
		//@{
		double ClockLead = 0.0;
		bool HasClock = false;
		//@}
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
		// The painted water of the last step, which says where it changed.
		std::shared_ptr<const scene::TerrainVolume> Painted;
		uint64_t Tick = 0;
		bool Ready = false;
	};

	// Registers `water.State`. Call it with the other component registrations,
	// before `ecs::Components::Seal`. Idempotent.
	void RegisterWaterTypes();

	// The world's water this tick: the step's own field when it has run, else a
	// fresh one.
	[[nodiscard]] const WaterField &CurrentWater(ecs::Store &store);

	// The same for the engine's own asking. `CurrentWater` counts as a script that reads the water,
	// which keeps the shores that follow a viewer awake.
	[[nodiscard]] const WaterField &TickWater(ecs::Store &store);

	// The water that was prepared last, this tick's or the one's before, or null in a world without any.
	// Look it up once and ask it of many boxes whether it `Reaches` them, which prepares none.
	[[nodiscard]] const WaterField *PreparedWater(ecs::Store &store);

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
