#pragma once

// What Studio's Physics Profiler shows of one world's contacts, joints and
// destruction, and the physics problems it lists before play.
//
// Pure reads of one store, so the panel and the headless tests ask the same
// questions. Live rows come from the last physics step; nothing is cached.

#include <engine/ecs/Entity.hpp>
#include <engine/scene/BreakGroup.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace studio {

	// One pair of colliders touching.
	struct ContactRow {
		engine::ecs::Entity A;
		engine::ecs::Entity B;
		engine::core::Vector3 Normal;
		uint8_t Points = 0;
		// The deepest overlap of its points, in metres.
		float Depth = 0.0f;
		bool Trigger = false;
	};

	// The contacts of the last step, in pair order. At most `limit` rows;
	// `total` is set to how many there were.
	std::vector<ContactRow> InspectContacts(const engine::ecs::Store &store, size_t limit, size_t &total);

	// One joint: a `Constraint` or a `WeldConstraint`.
	struct JointRow {
		engine::ecs::Entity Joint;
		bool Weld = false;
		bool Enabled = false;
		// Solved in the last step.
		bool Active = false;
		bool Broken = false;
		// Newtons and newton metres carried, and the limits that break it, zero
		// for none.
		float Force = 0.0f;
		float Torque = 0.0f;
		float BreakForce = 0.0f;
		float BreakTorque = 0.0f;
	};

	// Every joint in `store`, by entity id.
	std::vector<JointRow> InspectJoints(engine::ecs::Store &store);

	// One `BreakGroup`.
	struct BreakGroupRow {
		engine::ecs::Entity Group;
		size_t Standing = 0;
		size_t Fallen = 0;
		size_t Links = 0;
	};

	// A world's destruction: its limits, what it has done, and its groups.
	struct DestructionView {
		engine::scene::DestructionLimits Limits;
		engine::scene::DestructionState State;
		uint64_t DroppedReports = 0;
		size_t FallenPieces = 0;
		std::vector<BreakGroupRow> Groups;
	};

	DestructionView InspectDestruction(engine::ecs::Store &store);

	// Something that will not behave as authored once the world plays.
	struct PhysicsProblem {
		engine::ecs::Entity Instance;
		std::string Text;
	};

	// Problems Studio lists before play, by instance id and then in the order
	// they are checked: joints that join nothing or join across worlds, limits
	// whose lower end is above the upper, motors and servos without a force cap,
	// break limits that are not finite, break groups over the world's limits,
	// and a world whose 32 collision groups are all taken.
	std::vector<PhysicsProblem> ValidatePhysics(engine::ecs::Store &store);
}
