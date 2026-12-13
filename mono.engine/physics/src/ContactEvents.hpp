#pragma once

// The last part of a step: what began, kept and stopped touching.
//
// @tier L8 · shared

namespace engine::ecs {
	class Store;
}

namespace engine::physics {
	struct PhysicsScope;

	// Compares this step's manifolds with the pairs that touched last step, and
	// writes `PhysicsWorld::Events` and `PhysicsWorld::Reports`. Wakes the
	// sleepers whose contact a filter, a moved part or a removed part ended.
	void PublishContactEvents(ecs::Store &store, const PhysicsScope &scope);
}
