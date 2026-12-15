#pragma once

// A character something else carries: a seat, or its own ragdoll.
//
// While a root has a `CharacterHold` its controller does not step and nothing
// bumps into its capsule. Whoever holds it writes its place. The row sits on the
// root, and it replicates, so a client stops predicting a character that is not
// its own to move.
//
// Nothing here finds room to stand. A holder that lets go only stops holding;
// `physics::ReleaseHeldCharacters` puts the capsule back once there is a place
// for it.
//
// @tier L7 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/spatial/LayerMask.hpp>

#include <cstdint>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// What carries a character.
	//
	// @since v0.27
	enum class HoldKind : uint8_t { Seat, Ragdoll };

	// On a held character's root.
	//
	// @since v0.27
	struct CharacterHold {
		// The `Seat` or `RagdollController` that holds it.
		ecs::Entity By;

		// The `Humanoid` it is the root of.
		ecs::Entity Humanoid;

		// The collider's layer and mask from before.
		//@{
		spatial::LayerMask Layer{};
		spatial::LayerMask Mask{};
		//@}

		HoldKind Kind = HoldKind::Seat;

		// Whether `Mask` was its collision group's own, which may have changed
		// by the time it is let go.
		bool GroupMask = true;

		// Explicit padding.
		uint8_t Reserved[6] = {};
	};

	// The part physics moves for `humanoid`: its `RootPart`, or itself.
	ecs::Entity RootOfHumanoid(const ecs::Store &store, ecs::Entity humanoid);

	// The hold on `humanoid`'s root, or null.
	const CharacterHold *HoldOf(const ecs::Store &store, ecs::Entity humanoid);

	// Takes `humanoid` for `by`. A seated character may be taken by a ragdoll,
	// and the seat finds out; otherwise one already held is refused, and so are a
	// replica, anything that is not a character in the world with a capsule, and
	// a dead character for a seat.
	//
	// A seat leaves the capsule where queries find it. A ragdoll hides it, since
	// its limbs are what can be hit.
	bool HoldCharacter(ecs::Store &store, ecs::Entity humanoid, HoldKind kind, ecs::Entity by);

	// Lets `humanoid` go at `frame`, the capsule's centre, moving at `velocity`.
	// Its controller steps it from the next step on.
	bool ReleaseCharacter(
		ecs::Store &store, ecs::Entity humanoid, const core::CFrame &frame, const core::Vector3 &velocity
	);

	// Registers the component and its description.
	void RegisterCharacterHoldComponent();
}
