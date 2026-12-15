#pragma once

// What a `scene::Constraint` is carrying, and which ones gave way.
//
// A joint with a `BreakForce` or `BreakTorque` is switched off by the step whose
// solve loads it past either: `Enabled` goes off, `Broken` goes on, and one
// `JointBreak` says why. Physics does nothing else about it. Sound, debris and
// damage are the reader's.
//
// @tier L8 · shared

#include <engine/ecs/Entity.hpp>

#include <cstdint>
#include <span>

namespace engine::ecs {
	class Store;
}

namespace engine::physics {

	// Which load a broken joint was over. Force, when it was over both.
	//
	// @since v0.27
	enum class JointBreakReason : uint8_t { Force = 0, Torque = 1 };

	// One joint that broke.
	//
	// @since v0.27
	struct JointBreak {
		ecs::Entity Constraint;
		// The parts it joined. `Part1` is null for one pinned to the world.
		ecs::Entity Part0;
		ecs::Entity Part1;
		// What it was carrying, in newtons and newton metres.
		float Force = 0.0f;
		float Torque = 0.0f;
		JointBreakReason Reason = JointBreakReason::Force;
		// The world tick it broke on, and which physics step of it, from zero.
		uint64_t Tick = 0;
		uint32_t Step = 0;
	};

	// What a joint is carrying.
	//
	// @since v0.27
	struct JointLoad {
		// Whether physics has solved it: it is enabled, joins two parts of one
		// physics root and is inside the joint limit.
		bool Active = false;
		// Newtons and newton metres, over the last step that solved it. A joint
		// whose parts sleep keeps what it carried when they fell asleep.
		float Force = 0.0f;
		float Torque = 0.0f;
	};

	// The joints that broke this tick, by step and then by constraint id.
	//
	// Valid until the next physics step. Empty on a tick that broke none.
	//
	// @param root A physics root, or null for Workspace.
	std::span<const JointBreak> JointBreaks(const ecs::Store &store, ecs::Entity root = {});

	// The same for the last tick that stepped, whichever it was, for a reader
	// that runs before physics in its tick. `JointBreak::Tick` says which.
	std::span<const JointBreak> LatestJointBreaks(const ecs::Store &store, ecs::Entity root = {});

	// What `constraint` is carrying. All zero for anything physics is not solving.
	JointLoad JointLoadOf(const ecs::Store &store, ecs::Entity constraint);
}
