#pragma once

// Finds how fast time runs for each body, and keeps it on the body as `scene::BodyRate`.
//
// One rate for a body, and one for all that is welded together, taken at the centre of mass.
// Everything below reads the row; only this asks the `scene::TimeField`.
//
// @tier L8 · shared

#include <engine/ecs/Entity.hpp>

#include <span>

namespace engine::ecs {
	class Store;
}

namespace engine::physics {

	// Gives every awake body of Workspace the rate of its place, turns its motion with it, and
	// wakes what fell asleep on a body that time lets go. Runs once a tick as
	// `physics.body-rates`, before gravity. A replica's bodies come with theirs, so there it
	// does nothing.
	//
	// Costs a look at three counts in a world without a `TimeVolume` and a `LocalTime`.
	void SyncBodyRates(ecs::Store &store);

	// The same for these bodies alone, on any machine: what a client steps itself.
	void SyncBodyRates(ecs::Store &store, std::span<const ecs::Entity> bodies);

	// The same for one body that was just given a `Motion`, so that it does not spend its first
	// step in the time of the world.
	void SyncBodyRate(ecs::Store &store, ecs::Entity body);
}
