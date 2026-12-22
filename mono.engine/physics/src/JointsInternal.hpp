#pragma once

// The joints' per-root state and its registration, shared with `RootScope.hpp`
// so each physics root keeps anchors of its own.

#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/scene/Constraints.hpp>

#include <cstdint>
#include <vector>

namespace engine::physics {
	// The world frame a joint with a null `Attachment1` is pinned to, captured
	// from `Attachment0` the first step the joint is seen on that attachment.
	struct JointAnchor {
		ecs::Entity Owner;
		ecs::Entity Attachment0;
		core::CFrame World;
	};

	// One `WheelConstraint` of this step: where it is, what it was asked for and
	// what it stands on.
	struct WheelRun {
		ecs::Entity Owner;
		ecs::Entity Chassis;
		ecs::Entity Wheel;
		ecs::Entity Attachment0;
		ecs::Entity Attachment1;
		float Radius = 0.0f;
		// One when the joint's X axis points to the vehicle's right, minus one when
		// it points left.
		float AxleSign = 1.0f;
		// Where it hangs on its vehicle, in metres right and forwards of the
		// chassis.
		float Across = 0.0f;
		float Ahead = 0.0f;
		// Whether a controller decides the motor, rather than the joint itself.
		bool Driven = false;
		// Radians, radians per second about the joint's X axis, newton metres.
		float Steer = 0.0f;
		float Speed = 0.0f;
		float Torque = 0.0f;
		// The joint as the solver sees it, with the controller's motor.
		scene::Constraint Joint;
		// The contact that holds it up, and how squarely, from zero to one.
		ecs::Entity Ground;
		core::Vector3 Point;
		core::Vector3 Normal;
		float Holds = 0.0f;
	};

	// Per-root joint state. Only the world anchors outlive a step.
	struct JointState {
		std::vector<JointAnchor> Anchors;
		std::vector<JointAnchor> AnchorsNext;
		// Sorted ids of joints and welds refused for joining two physics roots,
		// so each is reported once rather than every step.
		std::vector<uint64_t> CrossRootReported;
		// The lowest id of each set of welds now contradicting itself, so each
		// set is reported once.
		std::vector<uint64_t> CyclesReported;
		// The step's wheels, in entity order. The solver's joints point into it.
		std::vector<WheelRun> Wheels;
	};

	// Registers `physics.JointState`, the primary root's joint state. Called
	// from `RegisterPhysicsComponents`.
	void RegisterJointComponents();

	// The primary root's joint state, created when missing, or null before
	// `RegisterJointComponents` has run.
	JointState *PreparedJointStateMutable(ecs::Store &store);

	struct PhysicsScope;

	// Lists the parts whose joint keeps them from colliding, before a stage
	// filters pairs, and the sets of bodies joints hold together, for the sweep.
	// Two that may collide again are woken to do so.
	void RefreshJointedPairs(ecs::Store &store, const PhysicsScope &scope);

	// Switches off the joints the last solve broke. Run after the step has
	// published, so nothing reads a constraint while it changes.
	void ApplyJointBreaks(ecs::Store &store, const PhysicsScope &scope);

	// Reports, once per joint, that `joint` was refused because its parts are
	// in different physics roots.
	//
	// @param state The root's joint state, or null to report every time.
	// @param joint The joint, weld or constraint row.
	// @param kind  What it is, for the message.
	void ReportCrossRootJoint(JointState *state, ecs::Entity joint, const char *kind);
}
