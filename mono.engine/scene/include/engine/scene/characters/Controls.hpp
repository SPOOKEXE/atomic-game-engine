#pragma once

// The camera the player drives, and the character they drive it around.
//
// **The arithmetic is here and the events are not**, which is the same split
// `replication::DistancePriority` makes and for the same reason: `input` is
// `client` tier, so a camera that consumed SDL events would be a camera only a
// client could have - and the studio, a replay and a headless test all need one.
// So the client writes `scene::InputState` and this reads it, which makes every
// line below runnable in a suite.
//
// **Roblox's vocabulary, and its defaults.** `CameraType.Custom` orbits at a zoom
// distance; `LockFirstPerson` is what full zoom-in becomes; shift-lock is a third
// mode rather than a flag on the first, because it is the one where the character
// turns with the camera instead of with its own velocity.
//
// @tier L7 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/core/types/Vector2.hpp>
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

	// How the live camera is driven.
	//
	// @since v0.10
	enum class CameraMode : uint8_t {
		// Orbits the subject at `Distance`, turned by the mouse. Roblox's
		// `Custom`, and what a player gets when nobody says otherwise.
		Classic = 0,

		// Sits at the subject's head and turns with the mouse. What full zoom-in
		// becomes, and what a shooter wants.
		//
		// **A mode rather than `Distance == 0`**, because the character's facing
		// rule differs: in first person the body turns with the camera, and a
		// classic camera at zero distance would leave it turning with its
		// velocity and looking wrong from the inside.
		LockFirstPerson = 1,

		// Third person, and the character faces where the camera faces.
		//
		// Roblox's shift-lock. The camera is over a shoulder rather than centred,
		// which is what makes it a distinct offset rather than only a facing rule.
		ShiftLock = 2,

		// Nothing here moves it. A script owns the `CFrame` outright.
		//
		// **What `workspace.CurrentCamera.CFrame = ...` needs to survive**: a
		// cutscene that set the camera every frame would otherwise fight this
		// controller, and the one that ran last would win - the bug
		// `client::BuildScriptedWorld` already records for `MoveCamera`.
		Scriptable = 3,
	};

	// How the player's camera is placed, and what it is looking at.
	//
	// A resource: there is one player at a keyboard. Which *camera* is live is
	// `ActiveCamera`; this is how it is being driven.
	//
	// @since v0.10
	struct CameraController {
		// Resolved root whose crossing serial this viewer last observed.
		// The authored target belongs to the active camera's CameraSubject.
		ecs::Entity TransitSubject;

		// Portal-carried reference axes. Position is always zero; the local
		// angles below own the user's input, so a rolled basis never needs Euler extraction.
		core::CFrame Basis;

		// Cumulative subject map last observed, used to consume several crossings
		// between presentations without losing the intermediate rotations or scale.
		core::CFrame TransitFrame;
		// Cumulative portal similarity scale seen by this viewer.
		float TransitScale = 1.0f;

		// Local pitch (X) and yaw (Y), in radians, relative to Basis.
		core::Vector2 Angles;

		// How far back the camera sits, in metres.
		float Distance = 12.0f;

		// The closest it may come.
		//
		// **Zero, and reaching it is what switches to first person.** Roblox does
		// the same, and the alternative - a separate key for first person - makes
		// the transition a jump rather than the continuous thing a player expects.
		float MinimumDistance = 0.0f;

		// Distance above MinimumDistance that enters first person. This length
		// travels with portal scale so a shrink does not change the camera mode.
		float FirstPersonTolerance = 0.01f;

		// The furthest it may go.
		float MaximumDistance = 40.0f;

		// How far one notch of the wheel moves it, in metres.
		float ZoomStep = 2.0f;

		// How fast `I` and `O` move it while held, in metres per second.
		//
		// **A rate rather than a step, because a key held has no "notch" to
		// count.** `I`/`O` are the pair a player without a wheel - a laptop
		// trackpad with scroll disabled, a controller mapped to the keyboard -
		// still has, and Roblox's own remap of the same idea. Zoomed the same
		// direction the wheel forward-scrolls: `I` in, `O` out, matching the
		// mnemonic "in"/"out" rather than the letters' keyboard order.
		//
		// @since v0.18
		float KeyZoomSpeed = 8.0f;

		// How far the camera turns per pixel of mouse motion, in radians.
		float Sensitivity = 0.0035f;

		// How far above the subject's origin the camera looks.
		//
		// A head offset. Without it a first-person camera sits at the character's
		// feet, which is the first thing anybody notices.
		float HeadHeight = 1.5f;

		// How far to the side a shift-locked camera sits, in metres.
		float ShoulderOffset = 2.0f;

		// The distance `PlaceCamera` uses in place of `Distance`, or negative
		// to use `Distance` itself.
		//
		// **A second field rather than a temporary write to `Distance`, and
		// that is the whole of why a poppercam needs one.** `Distance` is the
		// player's own setting - what the wheel and `I`/`O` change - and a
		// pass that shortened it to clear a wall would have nothing to
		// lengthen it back to once the wall was gone, short of remembering the
		// old value somewhere else. This *is* somewhere else: a client-tier
		// pass with a raycast, which `scene` cannot have on its own, writes
		// this every frame it runs and clears it to negative the moment
		// nothing is in the way - `Distance` never moves either way.
		//
		// **Negative rather than a bool beside it**, because the two states -
		// "clear" and "the distance is exactly zero" - are both real: a
		// poppercam that has pushed the eye all the way to the subject writes
		// zero here, and it has to read back as zero rather than as clear.
		//
		// @since v0.18
		float OccludedDistance = -1.0f;

		// Pointer work collected between presentations. Hosts that call
		// LatchCameraInput use this consumer-owned latch instead of the latest
		// raw input sample. Script input queries still see that raw sample.
		core::Vector2 PendingTurn;
		// Wheel movement accumulated until the next camera update.
		float PendingWheel = 0.0f;
		// Whether PendingTurn came from the latched pointer path.
		bool BufferedPointer = false;
		// Explicit padding for deterministic controller snapshots.
		uint8_t PointerReserved[3] = {};

		// Which of the subject's portal crossings this camera has already
		// turned for.
		//
		// **The consumer's half of `scene::PortalTransit`**, and it is on the
		// controller rather than beside the counter because it is a fact about
		// this *viewer*: two clients watching the same character each have to
		// turn their own eye once, and a flag on the body would let the first
		// one to read it clear the news for everybody else. Zero is "seen
		// nothing", which is what a camera holds before its subject has been
		// anywhere.
		//
		// @since v0.15
		uint32_t SeenTransit = 0;

		// How the current eye is driven. Camera.CameraType projects this resource:
		// Custom selects Classic and Scriptable leaves the pose to authored code.
		// Inactive cameras read Custom; only the current eye can change the mode.
		CameraMode Mode = CameraMode::Classic;

		// Whether the player may turn the camera at all.
		//
		// **The "enable/disable" half of `ROADMAP.md`'s controls item**, and it is
		// separate from `Scriptable`: a disabled camera keeps its mode and stops
		// responding, so re-enabling it puts the player back where they were. A
		// script that switched to `Scriptable` and back would have lost the
		// angles.
		bool Enabled = true;

		// Named tail padding keeps the eight-byte-aligned snapshot representation deterministic.
		uint8_t Reserved[6] = {};
	};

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

	// Turns this frame's input into camera angles and a zoom distance.
	//
	// **Reads `InputState` and writes `CameraController`, and touches no
	// `Transform`.** Placing the camera is `PlaceCamera` below; splitting the two
	// is what lets a test drive the angles without a camera existing, and what
	// lets a replay feed recorded input through the same arithmetic.
	//
	// Does nothing when the controller is disabled or `Scriptable`.
	//
	// **Except for the portal turn, which happens first and happens anyway.**
	// See `FollowPortalTransit`: a disabled camera still belongs to a body that
	// may have gone through a hole, and a scripted one still hands its yaw to
	// `ReadMoveIntent`. Skipping it for either would leave the yaw pointing at
	// the room the player came from.
	//
	// @param store The world.
	// @return `true` when the angles or the distance moved.
	bool UpdateCameraControl(ecs::Store &store);

	// Call once after each input write when input and presentation have separate
	// clocks. UpdateCameraControl consumes the accumulated pointer work once.
	void LatchCameraInput(ecs::Store &store);

	// Consumes the subject's cumulative portal map relative to this viewer's last
	// baseline. Full rotation and scale survive skipped presentations, and the
	// baseline advances only after a valid camera mapping succeeds.
	// Called before input, including when camera input is disabled or Scriptable.
	// @return True when a new crossing was applied.
	bool FollowPortalTransit(ecs::Store &store);

	// World direction for movement and body facing, excluding local pitch.
	//
	// @param controller The camera controller carrying the local heading.
	// @return The horizontal world direction.
	core::Vector3 CameraHeading(const CameraController &controller);

	// Desired pose before portal-arm mapping and collision avoidance. The explicit
	// distance lets the occlusion query test the requested arm without cached shortening.
	core::CFrame
	CameraOrbit(const CameraController &controller, const core::Vector3 &subjectPosition, float distance);

	// Places the live camera from its carried basis and local input angles.
	//
	// **Separate from `UpdateCameraControl` for that function's reason**, and with
	// one more: a cutscene may want the placement without the input, and an editor
	// wants neither.
	//
	// A controller with no subject leaves the camera where it is, which is what
	// makes a free-fly camera possible without a fourth mode.
	//
	// @param store   The world.
	// @param subject Where to treat the subject's root as standing instead of
	//                its `Transform`, for a client drawing its own character
	//                from a prediction the rows do not hold.
	// @return `true` when a camera was placed.
	bool PlaceCamera(ecs::Store &store, const core::CFrame *subject = nullptr);

	// Resolves a camera's target to the part it follows. Humanoids use RootPart;
	// a subject carrying its own Transform remains a supported simple rig.
	// Missing or destroyed targets return NULL_ENTITY and leave the camera free.
	ecs::Entity CameraSubjectRoot(const ecs::Store &store, ecs::Entity camera);

	// What the player is asking their character to do this frame.
	//
	// @since v0.14
	struct MoveIntent {
		// Where they want to go, in world space, already normalised.
		core::Vector3 Direction;

		// Whether the jump key went down this frame.
		bool Jump = false;
	};

	// Reads the keyboard into an intent, and applies it to nothing.
	//
	// **Split out of `UpdateCharacterControl` because a connected client needs
	// the intent without the application.** A client does not simulate its own
	// character - the host does, and the client sends what it wants through
	// `game::MoveInput` - so the arithmetic that turns W into "away from the
	// camera" has to be reachable on its own. The alternative was a second copy
	// of it in `mono.client`, which is where the diagonal-speed bug would come
	// back.
	//
	// Const, because it writes nothing at all.
	//
	// @param store The world.
	// @return The intent. Zero direction and no jump when the window is not
	//         focused or the world has no `InputState`.
	MoveIntent ReadMoveIntent(const ecs::Store &store);

	// What the player is aiming at, and whether they asked to act on it.
	//
	// @since v0.15
	struct AimIntent {
		// Where the eye is and which way it is pointing, in world space.
		core::Ray Ray;

		// Whether the primary button went down since a tick last consumed the
		// edges.
		//
		// **A tap and not a hold**, which is `MoveIntent::Jump`'s distinction
		// and matters more here: a hold would fire once per tick for as long as
		// the button is down, and a client cannot be trusted with the rate.
		bool Fired = false;

		// Whether there was a camera to aim from at all.
		//
		// **Separate from `Fired`, because they fail differently.** A world with
		// no live camera and a player who did not click both produce "no shot",
		// and only one of them is a bug.
		bool Aimed = false;
	};

	// Reads the live camera and the pointer into an aim, and applies it to
	// nothing.
	//
	// **Here rather than in `mono.client`, for `ReadMoveIntent`'s reason.** A
	// client sends where it aimed and never what it hit - `Server::ApplyInputs`
	// states that division - so the arithmetic that turns a camera into a ray
	// has to be reachable without the thing that acts on it. The studio's
	// `PlayLink` needs the same ray with no socket in the middle, and two
	// copies of "which way is the player looking" is the shape that drifts and
	// drifts first in the editor.
	//
	// **The ray is the camera's and not the character's.** A shot starts at the
	// eye because that is what the player aimed with; a game that wants it to
	// start at a muzzle offsets it, and it is the *direction* that must not be
	// re-derived.
	//
	// Const, because it writes nothing at all. The consuming of the tap is the
	// caller's, through `InputState::ConsumeTaps`, exactly as it is for a jump.
	//
	// @param store The world.
	// @return The aim. `Aimed` is false when there is no live camera or no
	//         `InputState`, and `Fired` is false whenever the window is not
	//         focused.
	AimIntent ReadAimIntent(const ecs::Store &store);

	// Turns this frame's keyboard into `CharacterIntent`.
	//
	// **Relative to the camera's yaw, which is why it is here and not in
	// `physics`.** W means "away from the camera" and not "along +Z", and the
	// camera's yaw is `CameraController::Angles`.
	//
	// With a `LocalPlayer`, it writes that player's active character through
	// the `Player` lease the possession transaction granted. Without one (a
	// test world, an example scene with no `Players`), it steers every humanoid
	// no driver holds; a character with any lease is left to its driver.
	//
	// @param store The world.
	// @return How many humanoids were driven.
	size_t UpdateCharacterControl(ecs::Store &store);

	// Applies each humanoid's `CharacterIntent` to its body, plus any
	// `RootMotionDrive` recorded for that body this tick, and commits
	// `Humanoid::MoveDirection`. A latched jump is consumed whether or not the
	// body was on the ground to take it.
	//
	// **In the simulation and against the fixed tick**, because it writes a
	// `Motion` the physics step integrates. `UpdateCharacterControl` may run in
	// either phase - it only writes an intent - but this must not.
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

	// The direction a body faces instead of its walk: the camera's heading for
	// the body a shift-locked camera follows, nothing for any other.
	//
	// @param camera     The world's camera controller, if any.
	// @param cameraRoot The root the active camera follows.
	// @param body       The body being driven.
	// @return The heading to face, or nothing to face the walk.
	std::optional<core::Vector3>
	ShiftLockFacing(const CameraController *camera, ecs::Entity cameraRoot, ecs::Entity body);

	// The facing a step turns toward: the intent's when it names one, otherwise
	// what shift lock asked for, otherwise nothing (face the walk).
	std::optional<core::Vector3>
	FacingFor(const IntentCommand &command, const std::optional<core::Vector3> &shiftLock);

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
	// @param facing   What `FacingFor` answered.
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
