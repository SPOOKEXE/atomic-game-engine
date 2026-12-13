#pragma once

// The joints' per-root state and its registration, shared with `RootScope.hpp`
// so each physics root keeps anchors of its own.

#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>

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
