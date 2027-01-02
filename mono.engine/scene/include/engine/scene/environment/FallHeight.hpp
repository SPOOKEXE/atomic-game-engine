#pragma once

// How far down a world goes: what falls below it is removed.
//
// Gravity never stops on its own, so a body that leaves the edge of a map
// falls for ever, still simulated, and a player who does so never comes back.
// This is the world's answer, set through `Workspace.FallenPartsDestroyHeight`.
//
// @tier L7 · shared

#include <cstddef>
#include <limits>

namespace engine::ecs {
	class Scheduler;
	class Store;
}

namespace engine::scene {

	// The height below which a moving body is taken out of the world.
	//
	// @since v0.27
	struct FallHeight {
		// In world metres, not relative to a moved world origin. In a world with a round
		// body, metres over the zero height of the nearest one, so -500 is half a
		// kilometre into the ground. Negative infinity, the default, removes nothing.
		float Lowest = -std::numeric_limits<float>::infinity();
	};

	// How many ticks pass between two looks at what has fallen. A walk over
	// every simulated body, so not each tick; a body is at most this late.
	inline constexpr unsigned FALL_HEIGHT_TICKS = 15;

	// Removes every simulated body in `Workspace` that is below the world's
	// `FallHeight`.
	//
	// A living character dies there, through `TakeDamage`, so a player gets the
	// usual respawn. A player's dead one is left for that respawn to replace;
	// any other dead one is destroyed whole. A loose part is destroyed, and so
	// is the `Model` it leaves empty. A replica removes only what it made
	// itself: the authority removes the rest.
	//
	// @param store The world.
	// @return How many bodies it killed or destroyed.
	// @since v0.27
	size_t RemoveFallen(ecs::Store &store);

	// Runs `RemoveFallen` every `FALL_HEIGHT_TICKS` ticks, before simulation.
	//
	// @param scheduler The scheduler to add to.
	// @since v0.27
	void RegisterFallHeightSystem(ecs::Scheduler &scheduler);
}
