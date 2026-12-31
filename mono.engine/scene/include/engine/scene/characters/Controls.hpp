#pragma once

// The humanoid row and the step that drives a body from its intent.
//
// **Mechanism only.** Which key walks and how the camera turns is the default
// `PlayerModule`'s Luau policy (`ControlModule`, `CameraController`); what reaches
// this file is a `CharacterIntent` a lease holder wrote. `CutCamera` and
// `CameraSubjectRoot` are the camera primitives that policy and the hosts share.
//
// @tier L7 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/scene/characters/Intent.hpp>

#include <cstdint>
#include <optional>
#include <string_view>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	struct Motion;

	// What makes a part a character somebody drives.
	//
	// Tuning the bound Luau controller reads (`ctx.Humanoid`), the life, and
	// the ground facts the step commits. Movement policy is the controller's
	// (`CharacterController.Motor`); the state is `CharacterState` beside this.
	//
	// **The life arrived at v0.15 and it is what "dead" means.** Until then a
	// character died by being destroyed and `UpdateRespawns` measured the delay
	// from the tick a player was first seen with no body, which is Roblox's
	// *delay* with Roblox's *trigger* missing. `scene::TakeDamage` and
	// `scene::IsDead` are the two functions that gap needed;
	// `Characters.hpp` carries what happens at zero.
	//
	// @since v0.10
	struct Humanoid {
		// The part this steers, or a null entity when it steers the entity it
		// is on.
		//
		// **Roblox puts a `Humanoid` beside the parts rather than on one**, so
		// the thing that holds the walk speed and the thing the solver pushes
		// are two different rows - see `Characters.hpp`. A null handle means the
		// older arrangement, where a single part carries both, and that is what
		// every scripted NPC in the repository and every case in
		// `tests/Controls.cpp` still is.
		//
		// **Widest first**, so the object representation a snapshot writes holds
		// no padding between this and the vector below it.
		ecs::Entity RootPart;

		// What the last step stood on, or null while airborne. Committed by the
		// step from `physics::MoveCharacter`; the next step rides it.
		ecs::Entity GroundEntity;

		// Which way the character walked on the last step, in world space.
		//
		// **The committed output, not the input.** The character step writes it
		// from the `CharacterIntent` it acted on, which is Roblox's
		// `MoveDirection`: read-only to scripts, which steer through
		// `Humanoid:Move` or a driver lease instead. A direction and not a
		// velocity: how fast it goes is `WalkSpeed`.
		core::Vector3 MoveDirection;

		// The ground's normal as of the last step. While airborne it is the face
		// too steep to stand on that the body slides down, or straight up when it
		// touches none. Read-only to scripts.
		core::Vector3 GroundNormal{0.0f, 1.0f, 0.0f};

		// Knockback and impulses on the standing character, in metres per
		// second. `BasePart:ApplyImpulse` on the root adds to it, each step
		// decays it (`EXTERNAL_VELOCITY_DECAY`) and the motor adds what is left.
		// Zero in the air, where the root's velocity carries it. Read-only to
		// scripts.
		core::Vector3 ExternalVelocity;

		// How fast it walks, in metres per second.
		//
		// **Roblox's number is 16 and it is 16 *studs*.** A stud is about 0.28 m,
		// so the same feel in this engine's units is nearer 4.5 - see `JumpSpeed`
		// below for why the two are stated together and why the figure here is
		// not simply converted. Left where a run of the examples put it, because
		// what a character *feels* like is an authoring decision and not a units
		// bug the way the jump was.
		float WalkSpeed = 16.0f;

		// How fast it leaves the ground when it jumps, in metres per second.
		//
		// **50 was Roblox's `JumpPower`, and Roblox's gravity is 196.2.** That
		// pairing gives a jump about 6 studs high. `scene::Gravity` deliberately
		// does *not* copy 196.2 - this engine measures a part sized `2` as two
		// metres, so it uses Earth's 9.81 and says so at length - and 50 m/s
		// against 9.81 m/s² is an apex of a hundred and thirty metres, reached
		// five seconds after take-off.
		//
		// That is the bug somebody reports as "jump freezes in mid-air": the
		// character is not stuck, it is coasting through the top of an arc so
		// slow and so tall that a second of it looks like a hang, and the ground
		// it left is off the bottom of the screen. Nothing in the solver, the
		// sleep heuristic or the ground query is involved.
		//
		// The figure is chosen against the height rather than converted: half of
		// `CHARACTER_HEIGHT` is a jump you can read, and `v = sqrt(2 g h)` with
		// h = 2.5 m gives 7.
		float JumpSpeed = 7.0f;

		// `Humanoid.HipHeight`, in metres. On a rig that stands on its legs
		// (R6) it is how much higher than that the body is held, so 0 is
		// standing. On one that states a height (R15) it is the gap between the
		// ground and the bottom of the root part. The character step holds the
		// capsule `HoverOf` above the ground.
		float HipHeight = 0.0f;

		// The part of `HipHeight` the root's capsule already reaches down for:
		// what a motor rig was bound with, and 0 for the built-in R6 rig.
		float CapsuleHipHeight = 0.0f;

		// The `HipHeight` the last step stood at, so a character whose height is
		// lowered keeps its feet on the ground.
		float StoodHipHeight = 0.0f;

		// How far below the feet walkable ground is still stood on, in metres.
		// `physics::MoveCharacter` snaps a walking body down onto it, which is
		// what keeps a character on the ground walking down stairs and slopes.
		// Never applied while rising, so a jump leaves the ground.
		float GroundSnapDistance = 0.5f;

		// The tallest ledge the character walks up without jumping, in metres.
		//
		// A fifth of the R6 height, about a real step. Roblox's 2 studs is
		// about 0.6 m; a metre here lets the 1 m radius capsule climb a kerb
		// as tall as its own rounded base.
		float StepHeight = 1.0f;

		// The steepest ground it stands on, in degrees from level. Steeper is a
		// wall going up and a slide coming down. 53.13 is a surface normal with
		// an up component of 0.6, the engine's walkable limit before this was
		// a per-humanoid figure.
		float MaxSlopeAngle = 53.13f;

		// How much life is left. Zero is dead.
		//
		// **The authority's number, and a client's is a copy of it.**
		// `scene.Humanoid` replicates by the ordinary `scene.` prefix rule, so a
		// client reads this off its own store to draw a bar - and
		// `ecs::Store::SetProperty` refuses a write in a replica, which is where
		// this engine already answers "who owns a row" for every property there
		// is. `scene::TakeDamage` makes the same refusal for the C++ door, so
		// there is one answer rather than a script rule and a code rule.
		float Health = 100.0f;

		// The ceiling `Health` is clamped against.
		//
		// Roblox's hundred, so a game that sets neither gets a bar that starts
		// full and a hit that means a readable fraction of it.
		float MaxHealth = 100.0f;

		// How fast it swims, in metres per second. Zero is half of `WalkSpeed`, so one
		// that is held still by a `WalkSpeed` of zero does not swim off either.
		float SwimSpeed = 0.0f;

		// Whether something is under it, as of the last step.
		bool Grounded = false;

		// Whether the controller may move it.
		bool Enabled = true;

		// Whether the body turns to face where it is walking.
		//
		// **Roblox's field, and Roblox's default.** A humanoid with no facing
		// logic at all is not "facing forward" - it is frozen at whatever
		// orientation it spawned with, because nothing but this flag decides
		// what the motor does with the facing. Off is a real
		// case: a vehicle seat or a turret drives its own facing and would
		// otherwise fight this every tick.
		//
		// @since v0.18
		bool AutoRotate = true;

		// Whether the character is let go as a loose body: no walking, no
		// upright hold, no ground snap and no jump until it is false again.
		// `physics/PlatformStand.hpp` acts on it.
		bool PlatformStand = false;

		// Whether it swims where water reaches its chest. Without it the character
		// walks on the ground under the water.
		bool CanSwim = true;

		// Fills the object to a multiple of eight with no byte that nobody writes,
		// which `engine.scene.controls` measures.
		bool Reserved[3]{};
	};

	// The speed a humanoid swims at, in metres per second.
	inline float SwimSpeedOf(const Humanoid &humanoid) {
		return humanoid.SwimSpeed > 0.0f ? humanoid.SwimSpeed : humanoid.WalkSpeed * 0.5f;
	}

	// The most `Humanoid.HipHeight` may be, in metres.
	inline constexpr float MAXIMUM_HIP_HEIGHT = 100.0f;

	// The state a character with `PlatformStand` is in.
	inline constexpr std::string_view PLATFORM_STATE = "PlatformStanding";

	// How far above the ground the bottom of the root's capsule is held, in
	// metres. Negative when a rig's `HipHeight` is under what its capsule was made
	// for.
	inline float HoverOf(const Humanoid &humanoid) {
		return humanoid.HipHeight - humanoid.CapsuleHipHeight;
	}

	// Whether a humanoid has run out of life.
	//
	// **One spelling of the comparison, because three passes ask it.**
	// the state policy's `Dead`, `UpdateRespawns` starts the
	// respawn clock from it and `TakeDamage` uses it to make a death happen once
	// - and `<= 0` written out three times is three chances for one of them to
	// become `< 0` and quietly stop agreeing with the other two.
	//
	// @param humanoid The row to ask about.
	// @return `true` when `Health` has reached zero.
	// @since v0.15
	bool IsDead(const Humanoid &humanoid);

	// Holds a humanoid's life inside its ceiling: `MaxHealth` at least zero and
	// `Health` in [0, MaxHealth], a NaN of either reading as zero. Every engine
	// write to either field goes through this: `TakeDamage`, the script
	// properties, spawn, portal arrival, and the character step for rows that
	// arrived another way (a replicated delta, a loaded snapshot, a raw
	// `Store::Set`).
	//
	// @return `true` when either field changed.
	bool ClampHealth(Humanoid &humanoid);

	// Sets a discrete camera shot without sweeping or interpolating from its old pose.
	// Leaves subject and follow mode intact. Ordinary Transform writes remain motion.
	// Returns false for an incomplete camera or a non-finite/non-unit pose, without edits.
	bool CutCamera(ecs::Store &store, ecs::Entity camera, const core::CFrame &frame);

	// Resolves a camera's target to the part it follows. Humanoids use RootPart;
	// a subject carrying its own Transform remains a supported simple rig.
	// Missing or destroyed targets return NULL_ENTITY and leave the camera free.
	ecs::Entity CameraSubjectRoot(const ecs::Store &store, ecs::Entity camera);

	// The `Humanoid` class id, registering the scene tree on first call.
	//
	// The third of the tree's class accessors, beside `scene::PartClass` and
	// `scene::CameraClass` - it lives here rather than in `Part.hpp` because a
	// humanoid is the thing this file describes, and the character step is the
	// reason the class exists at all.
	//
	// @return The class id.
	ecs::ClassId HumanoidClass();
}
