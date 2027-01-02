#pragma once

// Choosing what a `MotionMatcher` plays.
//
// Each fixed tick, on the machine that owns the matcher, the movement a
// character is asked for is turned into a short path ahead of it. A few times
// a second the pose playing now and that path are looked for in the matcher's
// `MotionDatabase`, and when another frame continues both better, the track is
// pointed at it with an inertialised transition. From there it is an ordinary
// track: the clock advances it, the evaluator poses it and it replicates.
//
// @tier L12 · shared

#include <engine/ecs/Entity.hpp>

#include <cstddef>

namespace engine::ecs {
	class Scheduler;
	class Store;
}

namespace engine::assets {
	class PoseDatabase;
}

namespace engine::game {

	// Runs every playing matcher this store owns once.
	// @return How many changed clip or time.
	size_t MatchMotion(ecs::Store &store);

	// The decoded library of a `MotionDatabase` instance, decoded at most once
	// per edit, or null while it holds nothing readable. Valid until the next
	// call that changes the store.
	const assets::PoseDatabase *PoseDatabaseOf(ecs::Store &store, ecs::Entity database);

	// Names the resource decoded libraries are kept in.
	void RegisterMotionLibraries();

	// Adds `MatchMotion` after the character has stepped. Idempotent.
	void RegisterMotionMatchingSystem(ecs::Scheduler &scheduler);
}
