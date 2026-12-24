#pragma once

// The shores of a world: the `ShoreMap` of each `Ocean` with `ShoreWaves`, kept in
// step with the ground and the sea.
//
// The authority looks at the ground from above, a few cells a tick, and sends the
// heights in `scene::WaterTile` rows. It and its replicas then bake the map from
// those rows, so a replica needs no ground of its own and never sees another
// shore. A new map fades in over the one before.
//
// @tier L9 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/water/ShoreMap.hpp>

#include <cstddef>
#include <memory>

namespace engine::ecs {
	class Store;
}

namespace engine::water {
	// Oceans with a shore one world keeps, in entity order.
	inline constexpr size_t MAX_WATER_SHORES = 2;

	// The shore of one ocean as it is now.
	struct ShoreView {
		// The low corner of the box over X and Z, in the world.
		core::Vector3 Corner;
		std::shared_ptr<const ShoreMap> Map;
		// The map of the same box that `Map` takes over from, or null for the open sea.
		std::shared_ptr<const ShoreMap> Last;
		// How far that is, 0 to 1. `Last` counts for the rest.
		float Share = 1.0f;
	};

	// The shore of `body`, with a null `Map` while there is none.
	[[nodiscard]] ShoreView ShoreOf(const ecs::Store &store, ecs::Entity body);
}
