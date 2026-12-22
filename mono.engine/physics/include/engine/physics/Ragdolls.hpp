#pragma once

// Characters going limp and getting up again.
//
// `scene::RagdollController` says who should be limp and what the limbs are.
// This makes them: ordinary dynamic parts held by ordinary joints, which the
// shared solver steps like any others. They exist only while the character is
// down, as children of the controller, and a copy of the character has none.
//
// Going limp and getting up each happen whole, between two steps. Getting up
// needs room for the capsule; without it the character stays down and is tried
// again.
//
// @tier L8 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <span>

namespace engine::ecs {
	class Store;
}

namespace engine::physics {

	// The most limp characters one world has at a time. One past it goes limp when
	// another is up.
	inline constexpr size_t MAXIMUM_RAGDOLLS = 256;

	// How old a reported pose may be when its character goes limp, in seconds.
	inline constexpr float REPORTED_POSE_SECONDS = 0.5f;

	// How much farther from its rig's origin a reported bone may be than the limbs
	// reach at rest, in metres. Turning about the joints never takes one out of
	// that reach, so this is what an animation may move the body by itself.
	inline constexpr float REPORTED_POSE_SLACK = 1.0f;

	// One limb's bone in its rig's frame.
	//
	// @since v0.27
	struct LimbPose {
		ecs::Entity Bone;
		core::CFrame InRig;
	};

	// Keeps where a player's machine has the limbs of its own character, for the
	// moment that character goes limp. A server plays no animation, so it would
	// start every fall from the rest pose; this is the last pose its player saw.
	// Only the last one is kept, and one `REPORTED_POSE_SECONDS` old is not used.
	//
	// @param humanoid The character, on its feet.
	// @param pose     One entry for each of `scene::RagdollLimbs`, in any order.
	// @return `false`, with nothing kept, when the character has no enabled
	//         controller or is limp, a limb is missing, twice or not one of them,
	//         a frame is not finite or not a rotation, or a bone is out of reach.
	bool ReportLimbPose(ecs::Store &store, ecs::Entity humanoid, std::span<const LimbPose> pose);

	// Registers the component that keeps a reported pose, which is never saved and
	// never sent.
	void RegisterReportedPoses();

	// Makes every character limp that is asked to be, and gets up those that are
	// not any more. Before a step, and before `ReleaseHeldCharacters`.
	//
	// @return How many characters changed between the two.
	size_t StepRagdolls(ecs::Store &store);

	// Moves each limp character's root to its body, and asks those to get up that
	// have come to rest. After a step.
	//
	// @return How many are limp.
	size_t CarryRagdolls(ecs::Store &store);
}
