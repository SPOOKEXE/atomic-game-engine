#pragma once

// Where a world is being looked at from, for whatever is made only near somebody.
//
// @tier L7 · shared

#include <engine/core/types/Vector3.hpp>

#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// The active camera and the root of every player-owned character in the
	// world, in that order. A server has only the characters, and a replica the camera
	// and its own player's character.
	std::vector<core::Vector3> ViewerPositions(const ecs::Store &store);
}
