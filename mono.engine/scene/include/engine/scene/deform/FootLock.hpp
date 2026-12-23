#pragma once

// Feet that stay where they land.
//
// A `FootLockController` sits anywhere under an animated rig. After the clips
// have posed it and before springs swing, each leg is bent twice over: the
// stride is stretched or shortened to the speed the body really has, and while
// the clip says a foot is planted its ball is held on the spot it came down on.
// A foot the body has left behind steps to where the clip has it.
// The two-bone solver the IK controllers use does the bending; the foot keeps
// the turn the clip gave it.
//
// A leg is a foot bone, its parent and its parent's parent. Contact comes from
// two curves in the clips, 1 while a foot is planted, and counts once the ball
// is down to its height in the rest pose. Presentation only: it
// decides nothing, and every machine that draws the character works it out.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <unordered_map>

namespace engine::scene {

	// Holds the planted feet of the rig it sits under. An authored component.
	struct FootLockController {
		// The foot bones, or null for the rig's `LeftFoot` and `RightFoot`.
		ecs::Entity LeftFoot = ecs::NULL_ENTITY;
		ecs::Entity RightFoot = ecs::NULL_ENTITY;
		// The clip curves saying each foot is planted.
		core::Name LeftContact{"LeftFootContact"};
		core::Name RightContact{"RightFootContact"};
		// The point that stays put, in the foot bone's own frame, before the
		// rig's scale.
		core::Vector3 BallOffset{0.0f, -0.3f, -0.35f};
		// How far the clip may pull a held foot before it lets go, before the
		// rig's scale.
		float ReleaseDistance = 0.6f;
		// Seconds a foot takes to move on after it lets go or catches.
		float BlendTime = 0.12f;
		// How much of the stride is fitted to the body's real speed, 0 to 1.
		float StrideWarp = 1.0f;
		// Blend from the clip's legs, 0, to the corrected ones, 1.
		float Weight = 1.0f;
		// Whether planted feet are held at all.
		bool LockFeet = true;
		bool Enabled = true;
	};

	// One foot's state between frames.
	struct FootLockFoot {
		// Where the ball is held, in the ground's frame when it stands on
		// something and in the world otherwise.
		core::Vector3 Anchor;
		ecs::Entity Ground = ecs::NULL_ENTITY;
		// The ball as last drawn, and what is left to blend out.
		core::Vector3 Drawn;
		core::Vector3 Residual;
		// Seconds since the foot last caught or let go.
		float Since = 0.0f;
		// How high the foot is lifted on its way to where the clip has it.
		float Lift = 0.0f;
		bool Held = false;
		// Let go for distance, and not caught again until that has blended.
		bool Spent = false;
	};

	// One controller's two feet and the speed it has measured, between frames.
	struct FootLockState {
		std::array<FootLockFoot, 2> Feet;
		// The foot bones found by name for a controller that names none.
		std::array<ecs::Entity, 2> Bones{ecs::NULL_ENTITY, ecs::NULL_ENTITY};
		// The rig's place and the clock at the last step.
		core::Vector3 Place;
		double Elapsed = 0.0;
		// The body's speed over the clips', smoothed.
		float Stride = 1.0f;
		bool Started = false;
	};

	// Every controller's state, as a world resource that is never saved.
	struct FootLocks {
		std::unordered_map<ecs::Entity, FootLockState> Controllers;
	};

	// Corrects one controller's legs. The next call within the same tick gives
	// the same legs again.
	// @return `false` when it has no rig, no feet or is off.
	bool SolveFootLock(ecs::Store &store, ecs::Entity controller);

	// Corrects every enabled one, in entity order.
	size_t SolveFootLocks(ecs::Store &store);

	// Moves held feet with the world when its origin moves.
	void MoveFootLocks(ecs::Store &store, const core::Vector3 &delta);

	// A controller's state, or null before it has run.
	const FootLockState *FootLockStateOf(const ecs::Store &store, ecs::Entity controller);

	void RegisterFootLockComponents();
	void RegisterFootLockClasses(ecs::ClassId instance);
}
