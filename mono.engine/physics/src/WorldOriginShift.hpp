#pragma once

// Physics' part of moving a world's origin. See `world/WorldOrigin.hpp`.
//
// @tier L8 · shared

#include <engine/core/types/Vector3.hpp>

namespace engine::ecs {
	class Store;
}

namespace engine::physics {

	// Moves what physics remembers in world space by `delta` metres, as every
	// `Transform` moves by it: the warm-start contact points and the
	// static colliders the next rebuild compares sleepers against. The static
	// index rebuilds on the next step. A sleeper stays asleep and a contact
	// keeps its warm start.
	void ShiftPhysicsOrigin(ecs::Store &store, const core::Vector3 &delta);

	// Adds `ShiftPhysicsOrigin` to every `world::ShiftWorldOrigin`. Called by
	// `RegisterPhysicsComponents`.
	void RegisterPhysicsOriginShift();
}
