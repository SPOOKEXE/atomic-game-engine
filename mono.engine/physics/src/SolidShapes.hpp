#pragma once

// The solid colliders near a moving shape, resolved once so one move can sweep
// against them many times. `MoveCharacter` gathers its whole envelope with this
// and runs every slide, step and ground probe against the result.

#include <engine/core/types/AABB.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/physics/Shapes.hpp>

#include <cstddef>
#include <cstdint>
#include <span>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	struct Collider;
}

namespace engine::physics {

	// One solid collider and its resolved shape.
	struct SolidShape {
		ecs::Entity Owner;
		ShapeInstance Shape;
		// Which bake of its geometry this is (`scene::CollisionShapes`), or zero for a
		// shape that has none. No two bakes of a process share one.
		uint64_t Edition = 0;
	};

	// What `GatherSolidShapes` found.
	struct SolidGather {
		// How many of the output span are filled.
		size_t Count = 0;
		// False when there was no index or more candidates than fit.
		bool Complete = false;
	};

	// Every solid collider in either index whose bound meets `box`, admitted by
	// `self`'s layer and mask both ways, except `ignore`, what its character wears
	// and triggers, sorted by entity id so a caller's tie-breaks do not depend on
	// the grid walk.
	//
	// @param store  The world, read only.
	// @param box    The world-space region to gather.
	// @param self   The mover's collider, for its layer and mask.
	// @param ignore The mover itself, a character's root or a lone body.
	// @param out    Filled with the shapes found.
	// @return How many were written and whether that is all of them.
	SolidGather GatherSolidShapes(
		const ecs::Store &store,
		const core::AABB &box,
		const scene::Collider &self,
		ecs::Entity ignore,
		std::span<SolidShape> out
	);
}
