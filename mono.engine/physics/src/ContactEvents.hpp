#pragma once

// The last part of a step: what began, kept and stopped touching.
//
// @tier L8 · shared

namespace engine::ecs {
	class Store;
}

namespace engine::physics {
	struct PhysicsScope;

	// Puts the pairs at rest that something may have ended back among the ones the
	// step asks about: those of a part that came, went or gained a `Motion` since
	// the last step, and those released by name. Before anything is published, so
	// the work limit counts them.
	void ReleaseRestingTouches(ecs::Store &store, const PhysicsScope &scope);

	// Compares this step's manifolds with the pairs that touched last step, and
	// writes `PhysicsWorld::Events` and `PhysicsWorld::Reports`. Wakes the
	// sleepers whose contact a filter, a moved part or a removed part ended.
	void PublishContactEvents(ecs::Store &store, const PhysicsScope &scope);
}
