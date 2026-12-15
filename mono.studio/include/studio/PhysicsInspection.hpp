#pragma once

// What Studio's Physics Profiler shows of one world's contacts, joints and
// destruction, and the physics problems it lists before play.
//
// Pure reads of one store, so the panel and the headless tests ask the same
// questions. Live rows come from the last physics step; nothing is cached.

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/BreakGroup.hpp>
#include <engine/scene/Constraints.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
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
	// welds that close a loop at a different pose than the rest of the loop
	// holds, continuous collision asked of a shape it is not done for, break
	// limits that are not finite, the vehicles and ragdolls
	// `physics::CheckVehicles` and `physics::CheckRagdolls` find wanting, break
	// groups over the world's limits, and a world whose 32 collision groups are
	// all taken.
	std::vector<PhysicsProblem> ValidatePhysics(engine::ecs::Store &store);

	// What the viewport's physics overlay draws.
	struct PhysicsOverlayWants {
		// Contact points and their normals.
		bool Contacts = false;
		// Joint attachments, the line between them, axes and limits.
		bool Joints = false;
		// Each body's centre of mass.
		bool Mass = false;
		// Bodies outlined green while awake, and in their sleeping set's colour
		// while asleep.
		bool Sleep = false;
		// Each wheel's line to where it touches the ground, and the normal there.
		bool Vehicles = false;
		// The limbs a standing ragdoll would make, and its joints' limits.
		bool Ragdolls = false;
	};

	// One world-space segment, coloured as imgui's `IM_COL32` packs it.
	struct OverlayLine {
		engine::core::Vector3 From;
		engine::core::Vector3 To;
		uint32_t Colour = 0;
	};

	// The physics overlay of what lies within `reach` metres of `eye`, at most
	// `limit` lines. A pure read of the last step, in entity order.
	std::vector<OverlayLine> PhysicsOverlayLines(
		engine::ecs::Store &store,
		const PhysicsOverlayWants &wants,
		const engine::core::Vector3 &eye,
		float reach,
		size_t limit
	);

	// One end of one limited axis of a constraint, which the viewport lets an
	// author drag.
	struct LimitHandle {
		uint8_t Axis = 0;
		bool Angular = false;
		bool Upper = false;
		// Where it is drawn, and the way it moves as its limit grows: along the
		// axis for a linear limit, round it for an angular one.
		engine::core::Vector3 Position;
		engine::core::Vector3 Direction;
		// What the limit is now, in metres or radians.
		float Value = 0.0f;
	};

	// The handles of `joint`, whose first attachment sits at `frame`.
	std::vector<LimitHandle>
	LimitHandles(const engine::scene::Constraint &joint, const engine::core::CFrame &frame);

	// How far a handle's limit moves when the pointer moves `along` pixels on
	// screen, where one unit of the handle's direction spans `unit` pixels.
	// Zero for a direction seen end on.
	float LimitDragDelta(float along, float unit);

	// `joint` with one handle's limit at `value`, kept on its side of the other
	// end. Nothing for a value that is not finite.
	std::optional<engine::scene::Constraint>
	WithLimit(const engine::scene::Constraint &joint, const LimitHandle &handle, float value);
}
