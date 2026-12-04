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

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	struct Motion;

	// What makes a part a character somebody drives.
	//
	// **Deliberately small.** `ROADMAP.md` says "basic character controls" and the
	// instruction beside it says to spend the time on the particles instead, so
	// this is a capsule, a speed, a jump, a life and whether the ground is under
	// it - and not a state machine, an animator, a ladder or a swim.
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

		// Which way the character walked on the last step, in world space.
		//
		// **The committed output, not the input.** `StepCharacters` writes it
		// from the `CharacterIntent` it acted on, which is Roblox's
		// `MoveDirection`: read-only to scripts, which steer through
		// `Humanoid:Move` or a driver lease instead. A direction and not a
		// velocity: how fast it goes is `WalkSpeed`.
		core::Vector3 MoveDirection;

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

		// How tall the capsule is, in metres.
		//
		// **The one capsule dimension that lives here, and the width
		// deliberately does not.** A `Radius` sat beside this from v0.10 to
		// v0.19 with two writers and no reader anywhere in the tree - the
		// physics sweep takes the width from `Collider::Extent`, which is the
		// row the broad phase and the narrow phase both already read, and a
		// second answer to how wide a character is is the duplication root
		// `AGENTS.md` rule 2 opens by refusing. This one is different: the
		// ground ray's origin is `Position - Height/2` and there is no collider
		// field that says where the feet are.
		float Height = 5.0f;

		// How far below the feet counts as standing on something.
		//
		// **Not zero, and this is the number that decides whether walking down a
		// slope feels right.** A ray exactly to the feet loses the ground for a
		// frame every time the character steps off a lip, so it falls and lands
		// repeatedly on a surface it never actually left. A tenth of a metre of
		// tolerance is what turns that into walking.
		float GroundTolerance = 0.15f;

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

		// Whether something is under it, as of the last step.
		bool Grounded = false;

		// Whether the controller may move it.
		bool Enabled = true;

		// Whether the body turns to face where it is walking.
		//
		// **Roblox's field, and Roblox's default.** A humanoid with no facing
		// logic at all is not "facing forward" - it is frozen at whatever
		// orientation it spawned with, because nothing but this flag decides
		// what `StepCharacters` does with `Motion::Angular.Y`. Off is a real
		// case: a vehicle seat or a turret drives its own facing and would
		// otherwise fight this every tick.
		//
		// @since v0.18
		bool AutoRotate = true;

		// Explicit padding. An `ecs::Entity` aligns to eight, so this object
		// rounds up to a multiple of eight: 8 + 12 + 24 + 3 + 1 is 48.
		// `engine.scene.controls` measures the size against the sum of the
		// members, so a field added in the middle fails there rather than
		// writing uninitialised bytes into a snapshot.
		uint8_t Reserved = 0;
	};

	// Whether a humanoid has run out of life.
	//
	// **One spelling of the comparison, because three passes ask it.**
	// `StepCharacters` refuses to drive a dead body, `UpdateRespawns` starts the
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
	// properties, spawn, portal arrival, and `StepCharacters` for rows that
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

	// Applies each humanoid's `CharacterIntent` to its body, plus any
	// `RootMotionDrive` recorded for that body this tick, and commits
	// `Humanoid::MoveDirection`. A latched jump is consumed whether or not the
	// body was on the ground to take it.
	//
	// **In the simulation and against the fixed tick**, because it writes a
	// `Motion` the physics step integrates. Whatever writes the intent may run
	// in either phase, but this must not.
	//
	// **A dead humanoid is skipped, which is what makes a body stay where it
	// fell.** Roblox leaves the corpse for `Player.RespawnTime` and then replaces
	// it; the gate is here rather than on the intent because this is the half
	// that reaches a `Motion` - a dead character keeps whatever momentum killed
	// it and then falls, instead of walking on with the last direction its owner
	// pressed.
	//
	// **Ground detection is a downward ray and the query is the caller's.** This
	// module may not link `physics`, so `Grounded` is read rather than computed:
	// whoever installs these systems runs the raycast and writes the flag, exactly
	// as `replication::DistancePriority::Blocked` takes its occlusion from
	// outside. `client::InstallControls` is that caller.
	//
	// @param store The world.
	// @param delta The tick's own delta, in seconds.
	// @return How many humanoids moved.
	size_t StepCharacters(ecs::Store &store, float delta);

	// The facing a step turns toward: the intent's when it names one, otherwise
	// nothing (face the walk).
	std::optional<core::Vector3> FacingOf(const IntentCommand &command);

	// Drives one humanoid's body for a tick: the walk replaces the horizontal
	// velocity, a jump on the ground sets the vertical, and the body turns
	// toward `facing`, or its walk, at the character turn rate. Commits
	// `command.Move` as `Humanoid::MoveDirection`.
	//
	// `StepCharacters` runs it for every humanoid. A client runs it for the
	// character it predicts, so the two drive a body the same way.
	//
	// @param humanoid The humanoid; its committed direction is written.
	// @param command  What the intent asks for this tick.
	// @param motion   The body's velocity, written.
	// @param frame    The body's pose, for the facing turn.
	// @param facing   What `FacingOf` answered.
	// @param delta    The tick's length, in seconds.
	void DriveHumanoid(
		Humanoid &humanoid,
		const IntentCommand &command,
		Motion &motion,
		const core::CFrame &frame,
		const std::optional<core::Vector3> &facing,
		float delta
	);

	// The `Humanoid` class id, registering the scene tree on first call.
	//
	// The third of the tree's class accessors, beside `scene::PartClass` and
	// `scene::CameraClass` - it lives here rather than in `Part.hpp` because a
	// humanoid is the thing this file steers, and `StepCharacters` is the
	// reason the class exists at all.
	//
	// @return The class id.
	ecs::ClassId HumanoidClass();
}
