#pragma once

// The scene's side of a world origin: what follows it, and what moves with it.
//
// The origin itself, the shift and the conversions are `world/WorldOrigin.hpp`.
// See "The world's origin" in `docs/engine/PHYSICS.md`.
//
// @tier L7 · shared

#include <engine/ecs/Entity.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::ecs {
	class Store;
	class Scheduler;
}

namespace engine::scene {

	// Where the clients of a Play authority look from, told by the host that runs both.
	// Resource: local, never saved or sent. `FollowWorldOrigin` reads these in place of the
	// authority's own camera, which nobody looks through.
	struct OriginOnlookers {
		// Places in the world, so a shift leaves them as they are.
		std::vector<world::WorldPoint> Eyes;
	};

	// Moves the origin to the step nearest the middle of everybody when that is
	// farther from it than `StreamingSettings::OriginDistance`, or than
	// `world::WorldOrigin::RebaseDistance` in a world whose settings name none. A world
	// with a `TerrainPlanet` that names neither moves it past 2,048 m.
	//
	// Everybody is the players' characters, or the streaming leases when there
	// are no characters, or the active camera when there are neither. With one
	// character and a planet it is the camera alone once that is more than
	// `world::EXACT_REACH` from the character: an eye that flies free. Where a host
	// tells `OriginOnlookers`, those stand for the camera. While they
	// lie as far from their middle as the middle is from the origin, it stays:
	// moving would take it away from one of them. Does nothing on a replica,
	// which follows its authority.
	//
	// @return Whether the origin moved.
	bool FollowWorldOrigin(ecs::Store &store);

	// Why one origin does not serve everybody in this world, as a sentence for
	// its author, or empty when it does. It does while everybody is within
	// `world::EXACT_REACH` of it. A player who falls without end is named as that.
	std::string OriginAdviceOf(ecs::Store &store);

	// The same for points an author placed: one origin serves those within
	// `2 * world::EXACT_REACH` of each other on each axis.
	//
	// @param what What the points are, as "players" or "spawns".
	std::string OriginAdviceFor(std::span<const world::WorldPoint> points, std::string_view what);

	// Adds `FollowWorldOrigin` to `PreSimulation`, and logs `OriginAdviceOf`
	// once. Register it before the systems that read
	// positions, so the whole tick sees one origin.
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
