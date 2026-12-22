#pragma once

// The spring chains' simulated joints, kept beside the store by its identity.

#include <engine/core/types/Vector3.hpp>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// Moves every spring chain of this world by `delta` without giving it
	// speed: the scene's part of a shift of the world's origin.
	void MoveSpringBones(const ecs::Store &store, const core::Vector3 &delta);
}
