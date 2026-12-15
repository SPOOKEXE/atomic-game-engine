#pragma once

// A character falling limp: what its limbs are, and the pose they give its
// bones.
//
// A `RagdollController` under a character's model or `Humanoid` may make that
// character limp. `physics/Ragdolls.hpp` does the work: it holds the character
// (`CharacterHold.hpp`), stands one body at each limb's bone, joins them, and
// takes them away again when the character gets up. Between the two,
// `PoseRagdolls` turns the bones to the bodies on every machine that draws.
//
// The limbs are the `RagdollLimb` children of the controller, or the built-in R6
// ones when it has none. They name bones and groups by text, and nothing here
// knows about players.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/Components.hpp>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// The state a limp character is in.
	inline constexpr std::string_view RAGDOLL_STATE = "Ragdoll";

	// The most limbs one ragdoll has. Later ones are left out.
	inline constexpr size_t MAXIMUM_RAGDOLL_LIMBS = 32;

	// How long the drawn pose takes to go from the animation to the limbs and
	// back, in seconds.
	inline constexpr float RAGDOLL_BLEND_SECONDS = 0.25f;

	// On a `RagdollController`.
	//
	// @since v0.27
	struct RagdollController {
		// The whole body, in kilograms, shared out by `RagdollLimb::MassShare`.
		float Mass = 80.0f;

		// The shortest time down, in seconds, and the speed the body has to come
		// to before it gets up by itself, in metres per second.
		//@{
		float MinimumTime = 1.5f;
		float RestSpeed = 0.5f;
		//@}

		// Moves every time the character goes limp and every time it gets up.
		uint32_t Revision = 0;

		// Whether the character may go limp. Turned off, one that is limp gets up.
		bool Enabled = true;

		// What is asked for: limp, or on its feet.
		bool Active = false;

		// Whether a live character that has come to rest gets up unasked.
		bool AutoRecover = true;

		// Whether the limbs are there. Physics sets it.
		bool Limp = false;

		// Whether the character would get up and has no room to.
		bool Blocked = false;

		// Explicit padding.
		uint8_t Reserved[3] = {};
	};

	// One limb, on a `RagdollLimb`. Lengths are those of the rig at its authored
	// size, so a scaled character has scaled limbs.
	//
	// @since v0.27
	struct RagdollLimb {
		// The middle of the body in its bone's frame.
		core::CFrame Offset;

		// The body's full size, in metres.
		core::Vector3 Size{1.0f, 1.0f, 1.0f};

		// How far the bone may turn from rest about the X, Y and Z axes it has at
		// rest, in degrees. An axis whose two are equal does not turn and one of
		// 180 and more turns freely, which makes a hinge and a ball of the same
		// three numbers.
		//@{
		core::Vector3 LowerAngles{-45.0f, -45.0f, -45.0f};
		core::Vector3 UpperAngles{45.0f, 45.0f, 45.0f};
		//@}

		// The share of the whole mass, beside the other limbs'.
		float MassShare = 1.0f;

		// The bone it moves.
		core::Name Bone;

		// The bone of the limb it hangs from. The first limb with none is the body
		// the character's root goes with, and needs no angles.
		core::Name ParentBone;

		// Limbs of one group pass through each other. A limb and the one it hangs
		// from always do. No name is a group of its own.
		core::Name Group;

		ShapeKind Shape = ShapeKind::Box;

		// Explicit padding.
		uint8_t Reserved[3] = {};
	};

	// On each limb body while the character is limp.
	//
	// @since v0.27
	struct RagdollBody {
		ecs::Entity Controller;
		ecs::Entity Bone;

		// The middle of the body in its bone's frame.
		core::CFrame Offset;

		// Its limb's place in the description, from the one the root goes with.
		uint32_t Index = 0;
	};

	// On a bone a limb turns, or has just let go of. Where the pose is drawn only:
	// never replicated.
	//
	// @since v0.27
	struct RagdollPose {
		// Where the limb last held the bone, in the world.
		core::CFrame World;

		// The bone's `Transform` as animation left it, and as this pose wrote it.
		// A bone still at `Written` is one animation does not write.
		//@{
		core::CFrame Animated;
		core::CFrame Written;
		//@}

		// From zero, all animation, to one, all limb.
		float Weight = 0.0f;
	};

	// The limbs as physics uses them: each after the one it hangs from, every
	// number finite and in range.
	//
	// @since v0.27
	struct RagdollLimbUse {
		RagdollLimb Limb;
		ecs::Entity Bone;
		// The limb it hangs from in the same list, or itself for the first.
		size_t Parent = 0;
	};

	// The `Humanoid` a controller makes limp, or null.
	ecs::Entity RagdollHumanoid(const ecs::Store &store, ecs::Entity controller);

	// The limbs `controller` would make of its character, whose root carries the
	// `Skeleton`. One whose bone the rig lacks, or that hangs from a limb that is
	// not there, is left out. Empty when no limb can be the first.
	std::vector<RagdollLimbUse> RagdollLimbs(const ecs::Store &store, ecs::Entity controller);

	// The built-in limbs of the R6 rig.
	std::vector<RagdollLimb> R6RagdollLimbs();

	// The bodies of a limp character, the one its root goes with first.
	std::vector<ecs::Entity> RagdollBodies(const ecs::Store &store, ecs::Entity controller);

	// Where the bone of `body` is for the body to be where it is.
	core::CFrame RagdollBoneFrame(const ecs::Store &store, ecs::Entity body);

	// Where `bone` sits in its rig's frame when nothing is playing.
	core::CFrame RestInRig(const ecs::Store &store, ecs::Entity bone);

	// Where `bone` sits in its rig's frame as animation left it, which is
	// `RestInRig` on a machine that plays none.
	core::CFrame PosedInRig(const ecs::Store &store, ecs::Entity bone);

	// The controller that makes `humanoid` limp: the first one beside it under
	// its character, or under it. Null when it has none.
	ecs::Entity RagdollControllerOf(const ecs::Store &store, ecs::Entity humanoid);

	// Turns the bones of every limp character to its bodies, blending from the
	// animated pose as it falls and back to it as it gets up. Runs where animation
	// is drawn, after it has written the bones and before anything reads them.
	//
	// @return How many bones were turned.
	size_t PoseRagdolls(ecs::Store &store);

	// Registers the components and the `RagdollController` and `RagdollLimb`
	// classes.
	//@{
	void RegisterRagdollComponents();
	void RegisterRagdollClasses();
	//@}
}
