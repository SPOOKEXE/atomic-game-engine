#pragma once

// A humanoid and the walking it knows, both written in code.
//
// The engine ships no captured motion, so a search over poses would have
// nothing to search. This is a small set that is honest about what it is: every
// clip is a root path, a list of footprints on the ground, and a body carried
// over them by two-bone legs. A planted foot does not move because its print
// does not, which makes the set a fair ruler for foot sliding too.
//
// The rig is 18 joints with Roblox R15 names, standing three metres under its
// root as the default character does, facing -Z. Every rest rotation is the
// identity, arms hanging.
//
// @tier L8 · shared

#include <engine/assets/Animation.hpp>
#include <engine/assets/Mesh.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace engine::assets {

	// One clip of the set. Joint 0 carries its travel over the ground.
	struct LocomotionClip {
		// Such as `Run`, `JogLeft`, `RunStart`, `WalkTurnLeft`.
		std::string Name;
		AnimationData Clip;
		// Whether the end meets the start.
		bool Looped = false;
	};

	// The clip curves that are 1 while a foot is planted.
	inline constexpr std::string_view LEFT_CONTACT_CURVE = "LeftFootContact";
	inline constexpr std::string_view RIGHT_CONTACT_CURVE = "RightFootContact";

	// The rig's name, for `AnimationClip::Rig` and `Skeleton::Rig`.
	inline constexpr std::string_view LOCOMOTION_RIG = "Humanoid";

	// The ball of the foot in its foot joint's frame: the point that stays put
	// while the heel lifts.
	inline constexpr core::Vector3 LOCOMOTION_FOOT_BALL{0.0f, -0.3f, -0.35f};

	// The joints, in palette order.
	std::vector<MeshJoint> LocomotionRig();

	// Every clip, in a fixed order, the same bytes on every call.
	std::vector<LocomotionClip> MakeLocomotionSet();
}
