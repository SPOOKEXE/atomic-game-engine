#pragma once

// Where the pipeline resolves surfaces and contact rules.
//
// @tier L8 · shared

#include <engine/physics/ContactResponse.hpp>

namespace engine::ecs {
	class Store;
}

namespace engine::physics {
	struct ColliderRecord;
	struct PhysicsScope;
	struct PlacedCollider;
	class PhysicsWorld;

	// Recompiles a root's contact rules when the authored table changed, and
	// wakes its sleepers so they settle under the new one. Run before a stage
	// asks about a rule.
	void RefreshContactRules(ecs::Store &store, const PhysicsScope &scope);

	// The placed shape a candidate source names, static or dynamic.
	const PlacedCollider &PlacedOf(PhysicsWorld &world, uint32_t source);

	// One collider's surface, with its velocity in world space.
	ContactSurface SurfaceOf(
		const ecs::Store &store,
		const CompiledContactRules &rules,
		const ColliderRecord &record,
		const PlacedCollider &placed
	);

	// What two surfaces and the rule that names them settle on.
	//
	// @param normal From `a` toward `b`.
	ContactResponse ResponseOf(
		const CompiledContactRules &rules,
		const ContactSurface &a,
		const ContactSurface &b,
		const core::Vector3 &normal
	);

	// The same read straight off a part, by the rules the last step compiled.
	ContactSurface SurfaceOfCollider(const ecs::Store &store, ecs::Entity collider, ecs::Entity root);

	// Whether the continuous sweep must let a pair through: a rule switched it
	// off, or it is a one-way pair on its passing side. Only worth asking when
	// `CompiledContactRules::CanPass`.
	bool SweepPasses(
		const ecs::Store &store,
		const PhysicsWorld &world,
		const ColliderRecord &a,
		const PlacedCollider &placedA,
		const ColliderRecord &b,
		const PlacedCollider &placedB
	);

	// Resolves every touching pair of this step, and takes out the manifolds,
	// touching and speculative, that a rule lets pass. Runs before the solver's
	// order over them is built.
	void ResolveContactResponses(const ecs::Store &store, PhysicsWorld &world, float deltaSeconds);
}
