#pragma once

// Turning `scene::Constraint` rows into the solver's joint blocks.
//
// A joint's error is measured at the pose its bodies end the step at, however
// far they turn on the way, and its rows point where it stands about halfway
// there. Both follow the bodies during the solve. Held at the start of the step
// instead, a light chain with a heavy end tears itself apart.
//
// @tier L8 · shared

#include "RigidBlocks.hpp"
#include "RootScope.hpp"

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/Constraints.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::physics {

	// The rows one joint may have, by what each is for. A row keeps its place
	// whichever axes are open, so its last impulse is found again by position.
	inline constexpr size_t JOINT_HOLD_LINEAR = 0;
	inline constexpr size_t JOINT_HOLD_ANGULAR = 3;
	inline constexpr size_t JOINT_DRIVE_LINEAR = 6;
	inline constexpr size_t JOINT_DRIVE_ANGULAR = 9;
	inline constexpr size_t JOINT_ROWS = 12;
	// Blocks those rows fill at most.
	inline constexpr size_t JOINT_BLOCKS = JOINT_ROWS / JointBlock::LANES;

	// One constraint the solver acts on this step. `Joint` points into the store,
	// which nothing changes until the solve is published.
	struct ActiveJoint {
		ecs::Entity Owner;
		const scene::Constraint *Joint = nullptr;
		// The parts its attachments sit on. A null `Part1` is the world.
		ecs::Entity Part0;
		ecs::Entity Part1;
		// The attachments in world space, at the integrated pose.
		core::CFrame Frame0;
		core::CFrame Frame1;
		// `JointSignature`, and the same for where its attachments sit on their
		// parts.
		uint64_t Signature = 0;
		uint64_t Placement = 0;
		// Their bodies' positions in `PhysicsWorld::Bodies`.
		uint32_t First = 0;
		uint32_t Second = 0;
	};

	// What the solver remembers of a joint between steps.
	struct JointRecord {
		ecs::Entity Owner;
		ecs::Entity Part0;
		ecs::Entity Part1;
		// Changes when anything that decides the rows' meaning does, and the
		// impulses then no longer apply.
		uint64_t Signature = 0;
		uint64_t Placement = 0;
		// Newton seconds, or newton metre seconds for an angular row.
		float Impulse[JOINT_ROWS] = {};
		// What it carried over the last step it was solved in, in newtons and
		// newton metres.
		float Force = 0.0f;
		float Torque = 0.0f;
	};

	// One end of a joint as its rows see it.
	struct JointEnd {
		core::Vector3 Centre;
		// The motion already spent on reaching the present pose.
		core::Vector3 Linear;
		core::Vector3 Angular;
		// Zero for an end nothing can move.
		float InverseMass = 0.0f;
		// World inverse inertia: xx, yy, zz, xy, xz, yz.
		float InverseInertia[6] = {};
	};

	// Finds every constraint the root solves this step, in entity order, and
	// captures the world frame of those pinned to the world. One with a field
	// that is not a number is left out.
	void GatherJoints(ecs::Store &store, const PhysicsScope &scope, std::vector<ActiveJoint> &joints);

	// The signature of a joint, for `JointRecord::Signature`.
	uint64_t JointSignature(const ActiveJoint &joint);

	// Writes a joint's rows for a step of `delta` seconds.
	//
	// @param last  Its impulses from the last step, already scaled to this one.
	// @param shape Filled with where the step began.
	// @param out   Filled from the front. `A`, `B`, `Source` and `Shape` are the
	//              caller's, and `AimJoint` sets the directions.
	// @return How many blocks were written.
	size_t BuildJoint(
		const ActiveJoint &joint,
		const JointEnd &first,
		const JointEnd &second,
		const float (&last)[JOINT_ROWS],
		float delta,
		JointShape &shape,
		JointBlock (&out)[JOINT_BLOCKS]
	);
}
