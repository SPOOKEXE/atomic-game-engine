#pragma once

// Parts a client welds for itself, riding what they are welded to.
//
// A world that simulates resolves its welds in the solver. A replica has no
// solver, and the parts it draws are put in place by interpolation and by
// `PoseCharacters`. So a sword a client script welds to a character's hand is
// carried here: after the limbs are posed and before anything is drawn.
//
// Only a `Weld` or `WeldConstraint` the client made is read, and only a part the
// client made is moved. The authority's parts stay where the authority says.
//
// @tier L7 · shared
// @since v0.27

#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <unordered_map>

namespace engine::ecs {
	class Scheduler;
	class Store;
}

namespace engine::scene {
	// The offsets this client's `WeldConstraint`s hold, as a store resource. A
	// `Weld` states its own, so it has no entry.
	struct LocalWeldOffsets {
		// The pair a constraint joins, and how they sat when it was first seen.
		struct Offset {
			ecs::Entity Part0;
			ecs::Entity Part1;

			// `Part1` in `Part0`'s frame when the pair was first seen.
			core::CFrame Frame;
		};

		std::unordered_map<ecs::Entity, Offset> Rows;
	};

	// Takes the offset of every client-made `WeldConstraint` not seen before, and
	// drops those that are gone.
	//
	// Run straight after scripts, before interpolation or animation moves a part:
	// the offset is the one the script saw when it made the weld.
	//
	// @return How many are held.
	size_t HoldLocalWelds(ecs::Store &store);

	// Moves every client-made part that is welded, directly or through others, to
	// a part somebody else places: an authority's part, a limb, or an anchored
	// part.
	//
	// @return How many parts moved.
	size_t FollowLocalWelds(ecs::Store &store);

	// Adds both to a replica's schedule: `hold-local-welds` after the tick's
	// scripts and `follow-local-welds` after the limbs are posed.
	void RegisterLocalWeldSystems(ecs::Scheduler &scheduler);
}
