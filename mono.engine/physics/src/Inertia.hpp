#pragma once

// Shared rigid-body inertia calculations.
//
// Contact impulses and persistent torques must use the same shape tensor. A
// second copy would make a body turn differently under a script load than it
// does under a contact.
//
// @tier L8 · shared

#include <engine/collision/CompoundHull.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/content/FittedShapes.hpp>

#include <array>

namespace engine::physics {

	// The inverse of each principal moment for a collider of `mass` kilograms.
	core::Vector3 InverseInertiaOf(const scene::Collider &collider, float mass);

	// The inertia tensor, xx, yy, zz, xy, xz, yz, of a body with the inverse
	// principal moments `inverse` about the axes of `frame`.
	void InertiaTensor(const core::Vector3 &inverse, const core::CFrame &frame, float (&out)[6]);

	// The tensor `inertia` of a body, given in the axes of `frame`, in world axes.
	void TurnTensor(const float (&inertia)[6], const core::CFrame &frame, float (&out)[6]);

	// The compound a part's collider is, or null for any other kind, one without
	// volume, and one that has not been split yet.
	const collision::CompoundHull *
	CompoundOf(const scene::ColliderShapes &shapes, ecs::Entity owner, const scene::Collider &collider);

	// The inertia tensor of a compound of `mass` kilograms about its centre of
	// mass, in its own axes.
	void CompoundInertia(const collision::CompoundHull &compound, float mass, float (&out)[6]);

	// A symmetric tensor, xx, yy, zz, xy, xz, yz, times a vector.
	core::Vector3 TimesTensor(const float (&tensor)[6], const core::Vector3 &vector);

	// Applies a world-space torque to a diagonal inverse tensor whose principal
	// axes are expressed in world space.
	core::Vector3 AngularAcceleration(
		const std::array<core::Vector3, 3> &principalAxes,
		const core::Vector3 &inverseInertia,
		const core::Vector3 &torque
	);
}
