#pragma once

// What each moving body weighs and what each contact did, for debug views.
//
// `PhysicsWorld::Bodies` holds only what the last solve gathered, so a body in
// free fall or asleep is not in it. These read the store and the last step's
// assemblies instead.
//
// @tier L8 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/physics/Contacts.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace engine::physics {
	class PhysicsWorld;

	// One dynamic body: a part, or parts welded together.
	struct BodyMass {
		// The part, or the assembly's root.
		ecs::Entity Root;
		// Parts that move as this body.
		uint32_t Parts = 1;
		// The centre of mass in world space, and the mass in kilograms.
		core::Vector3 Centre;
		float Mass = 0.0f;
		// The world inertia tensor about `Centre`: xx, yy, zz, xy, xz, yz.
		// Zero for a body that does not turn.
		float Inertia[6] = {};
		bool Turns = false;
	};

	// Every dynamic body in Workspace, by root id: falling, resting or asleep.
	// Parts are grouped by the welds the last step found, so before the first
	// step each part answers for itself.
	std::vector<BodyMass> InspectBodyMasses(ecs::Store &store);

	// What one manifold pushed with and what its surfaces agreed on.
	struct ContactPush {
		// Invalid for a part with no material.
		core::Name MaterialA;
		core::Name MaterialB;
		float StaticFriction = 0.0f;
		float DynamicFriction = 0.0f;
		float Restitution = 0.0f;
		// The last step's impulses summed over its points, in newton seconds.
		float Normal = 0.0f;
		float Friction = 0.0f;
		// The impulse `B` took at each point, friction included.
		core::Vector3 Points[ContactManifold::MAXIMUM_POINTS];
	};

	// The pushes of the first `limit` of `PhysicsWorld::Manifolds`, in its order.
	// A trigger, or a pair the solver skipped, pushed nothing.
	std::vector<ContactPush> InspectContactPushes(const PhysicsWorld &world, size_t limit);
}
