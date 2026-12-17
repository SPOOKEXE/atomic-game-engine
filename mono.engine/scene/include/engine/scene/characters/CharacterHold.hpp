#pragma once

// A character something else carries: a seat, its own ragdoll, or the solver.
//
// While a root has a `CharacterHold` its controller does not step. A seat or a
// ragdoll writes its place and nothing bumps into its capsule, and a client stops
// predicting it. `Humanoid.PlatformStand` instead makes the capsule an ordinary
// dynamic body that collides, which a client predicts by stepping it. The row
// sits on the root and replicates.
//
// Nothing here finds room to stand. A holder that lets go only stops holding;
// `physics::ReleaseHeldCharacters` puts the capsule back once there is a place
// for it.
//
// @tier L7 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/Components.hpp>
#include <engine/spatial/LayerMask.hpp>

#include <cstdint>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	struct CharacterState;
	struct Humanoid;

	// What carries a character.
	//
	// @since v0.27
	enum class HoldKind : uint8_t { Seat, Ragdoll, Platform };

	// On a held character's root.
	//
	// @since v0.27
	struct CharacterHold {
		// The `Seat` or `RagdollController` that holds it, or its own `Humanoid`
		// for `Platform`.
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

		// The root's body kind from before, for `Platform`.
		BodyKind Body = BodyKind::Kinematic;

		// Explicit padding.
		uint8_t Reserved[5] = {};
	};

	// The part physics moves for `humanoid`: its `RootPart`, or itself.
	ecs::Entity RootOfHumanoid(const ecs::Store &store, ecs::Entity humanoid);

	// The hold on `humanoid`'s root, or null.
	const CharacterHold *HoldOf(const ecs::Store &store, ecs::Entity humanoid);

	// Takes `humanoid` for `by`. A seated or platform standing character may be
	// taken by a ragdoll, and the seat finds out; otherwise one already held is
	// refused, and so are a replica, anything that is not a character in the world
	// with a capsule, and a dead character for a seat or a platform stand.
	//
	// A seat leaves the capsule where queries find it. A ragdoll hides it, since
	// its limbs are what can be hit.
	bool HoldCharacter(ecs::Store &store, ecs::Entity humanoid, HoldKind kind, ecs::Entity by);

	// Lets `humanoid` go at `frame`, the capsule's centre, moving at `velocity`.
	// Its controller steps it from the next step on.
	bool ReleaseCharacter(
		ecs::Store &store, ecs::Entity humanoid, const core::CFrame &frame, const core::Vector3 &velocity
	);

	// Sets `Humanoid::PlatformStand` on the authority. A character that can be let
	// go at once is, so a velocity written next lands on a loose body; the rest,
	// and getting up, are `physics::StepPlatformStands`'s.
	//
	// @return `false` for anything that is not a humanoid, and on a replica.
	bool SetPlatformStand(ecs::Store &store, ecs::Entity humanoid, bool standing);

	// Whether `humanoid` asks to be a loose body and may be one: alive, and with
	// the state enabled.
	bool WantsPlatformStand(const Humanoid &humanoid, const CharacterState &state);

	// What a loose body starts with: the velocity the walk had, with its knock and
	// what it stood on, and no ground. Writes the humanoid's ground facts.
	//
	// @param velocity The root's, as the last step left it.
	core::Vector3 LoosenedVelocity(
		const ecs::Store &store, Humanoid &humanoid, const core::Vector3 &position, core::Vector3 velocity
	);

	// Registers the component and its description.
	void RegisterCharacterHoldComponent();
}
