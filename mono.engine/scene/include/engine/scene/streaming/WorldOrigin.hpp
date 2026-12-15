#pragma once

// The scene's side of a world origin: what follows it, and what moves with it.
//
// The origin itself, the shift and the conversions are `world/WorldOrigin.hpp`.
// See X9 in `docs/system-plans/extreme-physics-streaming-spatial.md`.
//
// @tier L7 · shared

#include <engine/ecs/Entity.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <span>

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

	// Whether an instance is inside a `ViewportFrame`, whose contents have
	// coordinates of their own that no shift moves.
	bool HasOwnSpace(const ecs::Store &store, ecs::Entity instance);

	// Puts instances written down under another origin where they were in the
	// world, under this world's origin now. Everything beneath them goes too.
	//
	// @param roots The instances, each with its subtree.
	// @param from  Where the zero their positions are relative to is.
	void
	MoveToWorldOrigin(ecs::Store &store, std::span<const ecs::Entity> roots, const world::WorldPoint &from);

	// The scene's part of every shift: everything it holds in world space,
	// rows and resources, save what `HasOwnSpace` says is not. Features with
	// state on a device or in another world hold the origin instead
	// (`world::RegisterOriginHold`). Called by `RegisterStreamingComponents`.
	void RegisterWorldOriginComponents();
}
