#pragma once

// The scene's side of a world origin: what follows it, and what moves with it.
//
// The origin itself, the shift and the conversions are `world/WorldOrigin.hpp`.
// See X9 in `docs/system-plans/extreme-physics-streaming-spatial.md`.
//
// @tier L7 · shared

#include <engine/world/WorldOrigin.hpp>

namespace engine::ecs {
	class Store;
	class Scheduler;
}

namespace engine::scene {

	// Moves the origin to the step nearest the reference when the reference
	// is farther than `RebaseDistance` from it. The reference is the centre
	// of the streaming leases, or the active camera when there are none. Does
	// nothing on a replica, which follows its authority.
	//
	// @return Whether the origin moved.
	bool FollowWorldOrigin(ecs::Store &store);

	// Adds `FollowWorldOrigin` to `PreSimulation`. Register it before the
	// systems that read positions, so the whole tick sees one origin.
	void RegisterWorldOriginSystem(ecs::Scheduler &scheduler);

	// The origin's component, and the scene's part of every shift: every
	// `Transform` and `PreviousTransform`, attachments pinned to nothing, and
	// streaming leases. Called by `RegisterStreamingComponents`.
	void RegisterWorldOriginComponents();
}
