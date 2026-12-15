#pragma once

// The touching pairs no step looks at, because neither part moves.
//
// A crate asleep on a floor still touches it, and nothing tests the pair: both
// are in the static set. Such a pair leaves the list `Publish` merges each step
// and stands here, where it costs nothing. What could end it releases it: a part
// that gained a `scene::Motion`, left the world, was written to or was told to
// wake. `Publish` then asks about it again beside the pairs that move.
//
// Only Workspace has any. A `ViewportFrame` root has no list of what changed to
// release pairs by, so its pairs stay in the merge.
//
// @tier L8 · shared

#include "PairLinks.hpp"

#include <engine/physics/ContactReport.hpp>

#include <vector>

namespace engine::physics {

	struct RestingTouches {
		PairLinks Pairs;
		// What the report stream keeps about each pair, by slot.
		std::vector<ContactTouch> Touches;

		// Parts whose pairs are asked about again by the next `Publish`.
		std::vector<ecs::Entity> Released;
		// Every pair is, for a change that names no part.
		bool ReleasedAll = false;

		void Add(ecs::Entity a, ecs::Entity b, const ContactTouch &touch) {
			const uint32_t slot = Pairs.Add(a, b);
			if (slot >= Touches.size()) Touches.resize(slot + size_t{1});
			Touches[slot] = touch;
		}
	};
}
