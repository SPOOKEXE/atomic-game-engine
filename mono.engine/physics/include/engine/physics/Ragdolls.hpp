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

#include <cstddef>

namespace engine::ecs {
	class Store;
}

namespace engine::physics {

	// The most limp characters one world has at a time. One past it goes limp when
	// another is up.
	inline constexpr size_t MAXIMUM_RAGDOLLS = 256;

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
