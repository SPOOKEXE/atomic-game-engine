#pragma once

// The step of every simulated body, and the resource they are kept in.

#include <engine/water/WaterRegion.hpp>
#include <engine/water/WaterStep.hpp>

#include <memory>
#include <span>
#include <vector>

namespace engine::water {
	// Resource. Saved whole, so a replay goes on from the same water, and never
	// sent: a replica is sent the tiles.
	struct WaterRegions {
		std::vector<std::shared_ptr<WaterRegion>> Regions;
	};

	// The world's `WaterState`, made when there is none. Null when its type is not
	// registered.
	WaterState *EnsureWaterState(ecs::Store &store);

	// Registers `water.Regions`.
	void RegisterRegionTypes();

	// Queues a pour in `body`'s region. False before its ground is known, away from
	// its box, and when too many wait.
	bool PourInRegion(
		ecs::Store &store, ecs::Entity body, float cubicMetres, const core::Vector3 &place, float radius
	);

	// Finds ground, steps the grids and writes tiles on the authority. On a replica
	// finds ground and reads tiles.
	//
	// @param field The water of this tick, for the lakes and rivers that reach in.
	// @param wet   What floats, in entity order.
	void StepRegions(ecs::Store &store, const WaterField &field, std::span<const WetBody> wet, float seconds);
}
