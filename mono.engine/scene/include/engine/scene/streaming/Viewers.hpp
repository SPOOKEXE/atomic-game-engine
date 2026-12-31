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

	// What an eye sees through mouths of wormholes of this world, as if it looked from there and
	// had some of the way behind it.
	struct ViewThrough {
		// The middle of the mouth the view comes out of.
		core::Vector3 Place;
		// Metres of way up to it. A place is no nearer to the eye through the mouth than this and
		// its distance from `Place`, wherever in the openings the way goes.
		float Gone = 0.0f;

		bool operator==(const ViewThrough &) const = default;
	};

	// The mouths an eye sees out of within a range, by the shortest way to each through as many
	// others as lie on it. For what is made near whoever looks: it has to be there before the eye
	// has gone through. In an order that does not hang on where the eye is.
	//
	// @param range Metres of way after which nothing is of interest.
	std::vector<ViewThrough>
	ViewsThroughMouths(const ecs::Store &store, const core::Vector3 &eye, float range);
}
