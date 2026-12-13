#pragma once

// Where kinematic bodies have been told to be.
//
// @tier L8 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>

namespace engine::physics {
	struct PhysicsScope;

	struct BodyTarget {
		ecs::Entity Body;
		core::CFrame Frame;
		// Whether the last step took it there.
		bool Reached = false;
	};

	// Gives each body with a target the motion that ends this step on it, and
	// stops those the last step brought to theirs.
	void AimKinematics(ecs::Store &store, const PhysicsScope &scope);
}
