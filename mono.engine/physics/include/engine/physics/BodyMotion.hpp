#pragma once

// Script-facing body motion operations.
//
// `scene::Motion` remains the compact storage component. These operations live
// in physics because writing a sleeping body must wake the physics world before
// returning the component to its moving archetype.
//
// @tier L8 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

namespace engine::ecs {
	class Store;
}

namespace engine::physics {

	// The current world-space linear velocity, or zero for a static or sleeping
	// body.
	core::Vector3 LinearVelocity(const ecs::Store &store, ecs::Entity body);

	// The current world-space angular velocity, in radians per second, or zero
	// for a static or sleeping body.
	core::Vector3 AngularVelocity(const ecs::Store &store, ecs::Entity body);

	// The persistent world-space force in newtons, or zero for a non-body.
	core::Vector3 AppliedForce(const ecs::Store &store, ecs::Entity body);

	// The persistent world-space torque in newton metres, or zero for a non-body.
	core::Vector3 AppliedTorque(const ecs::Store &store, ecs::Entity body);

	// Whether a simulated body is currently asleep in the prepared physics world.
	bool Sleeping(const ecs::Store &store, ecs::Entity body);

	// Puts a dynamic body to sleep or wakes it, with everything welded to it.
	// Sleeping removes Motion so the normal dynamic and broad-phase queries skip
	// it. Waking restores a zero motion row and clears the rest timer, and the
	// bodies it slept with wake when the next step begins, as they do for every
	// operation below that says it wakes.
	bool SetSleeping(ecs::Store &store, ecs::Entity body, bool sleeping);

	// Sets a simulated body's linear velocity and wakes it. Static bodies and
	// non-finite values are refused. On the root of a standing character the part
	// its walk does not supply becomes its humanoid's `ExternalVelocity`, which
	// fades.
	bool SetLinearVelocity(ecs::Store &store, ecs::Entity body, const core::Vector3 &velocity);

	// Sets a simulated body's angular velocity and wakes it. Static bodies and
	// non-finite values are refused.
	bool SetAngularVelocity(ecs::Store &store, ecs::Entity body, const core::Vector3 &velocity);

	// Changes a dynamic body's linear velocity by impulse divided by its physical
	// mass, and wakes it. On a character's root (`scene::CharacterRoot`) the
	// change goes to its humanoid's `ExternalVelocity` while it stands, which its
	// controller adds to the walk, and to its velocity in the air. Other kinematic and static bodies are
	// refused.
	bool ApplyImpulse(ecs::Store &store, ecs::Entity body, const core::Vector3 &impulse);

	// The same at a world-space point, which also turns the body, and wakes it.
	// On a part welded to others the whole assembly answers. On a character's
	// root the point is ignored.
	bool ApplyImpulseAtPosition(
		ecs::Store &store, ecs::Entity body, const core::Vector3 &impulse, const core::Vector3 &position
	);

	// Changes a dynamic body's spin by a world-space angular impulse, in newton
	// metre seconds, about its centre of mass, and wakes it. A character's root
	// is refused.
	bool ApplyAngularImpulse(ecs::Store &store, ecs::Entity body, const core::Vector3 &impulse);

	// Has a kinematic body end the next physics step at `target`, pushing and
	// carrying what it meets on the way, and stop there. Set a new one before
	// every step to move it along a path. It wakes what the motion touches. The
	// target is neither saved nor replicated; where the body gets to is. Other
	// body kinds and non-finite frames are refused.
	bool SetKinematicTarget(ecs::Store &store, ecs::Entity body, const core::CFrame &target);

	// Puts a part, and everything the last step found welded to it, somewhere
	// else at once. Nothing on the way is touched. Its contacts are forgotten with
	// the impulses they carried, it keeps its velocity, and it and whatever slept
	// against it wake.
	bool Teleport(ecs::Store &store, ecs::Entity body, const core::CFrame &frame);

	// Has a change to a dynamic body's mass, density or collider felt at once.
	// Every step weighs the bodies it moves, so all this does is wake one that is
	// asleep.
	bool RebuildMass(ecs::Store &store, ecs::Entity body);

	// Replaces a dynamic body's persistent world-space force in newtons. A
	// nonzero load wakes it; zero clears without waking. The load is applied once
	// per completed physics step until changed.
	bool SetAppliedForce(ecs::Store &store, ecs::Entity body, const core::Vector3 &force);

	// Replaces a dynamic body's persistent world-space torque in newton metres.
	// A nonzero load wakes it; zero clears without waking. The load is applied
	// once per completed physics step until changed.
	bool SetAppliedTorque(ecs::Store &store, ecs::Entity body, const core::Vector3 &torque);

	// Wakes loaded dynamic bodies, applies `RigidBody` linear and angular
	// damping as drag, then adds their persistent forces and torques to
	// velocities for one physics step. Pipeline ownership calls this
	// immediately before integration.
	void ApplyPersistentLoads(ecs::Store &store);
}
