#pragma once

// `Humanoid.PlatformStand`: a character let go as a loose body.
//
// While it is true the root is an ordinary dynamic body
// (`scene::HoldKind::Platform`), so it falls, tumbles, and takes velocities,
// forces, joints and scripts writing its place as any part does. Set false, it
// gets up where it lies, upright, as out of a ragdoll, and waits held while there
// is no room to.
//
// The authority's word stands for such a body whoever plays it, so a server
// script's push is never lost to a claim. The player's machine predicts it with
// the same step: `StepPlatformBody` and `FindPlatformStandEnd` on its own copy.
//
// @tier L8 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <optional>

namespace engine::ecs {
	class Store;
}

namespace engine::physics {

	// Lets go of every character that asks to platform stand, and stands up every
	// one that no longer does. Before the character step and gravity.
	//
	// @return How many changed.
	// @since v0.27
	size_t StepPlatformStands(ecs::Store &store);

	// Commits the state of every platform standing character. After a step.
	//
	// @return How many there are.
	// @since v0.27
	size_t CarryPlatformStands(ecs::Store &store);

	// Where a platform standing `root` lying at `from` gets up, or nothing while
	// there is no room.
	//
	// @since v0.27
	std::optional<core::CFrame>
	FindPlatformStandEnd(const ecs::Store &store, ecs::Entity root, const core::CFrame &from);

	// Moves a copy of the loose `root` through one tick of the replica's world, as
	// the authority's step moves the body itself. The store is as it was after.
	//
	// @param frame   The copy's place, advanced.
	// @param linear  Its velocity, advanced, gravity included.
	// @param angular Its spin, advanced.
	// @return `false` with nothing changed when the world cannot step, or the root
	//         is joined to another moving part, which is not predicted.
	// @since v0.27
	bool StepPlatformBody(
		ecs::Store &store,
		ecs::Entity root,
		core::CFrame &frame,
		core::Vector3 &linear,
		core::Vector3 &angular
	);
}
