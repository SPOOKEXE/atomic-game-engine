#pragma once

// The binding between the engine's characters and the Luau module
// `StarterPlayer.CharacterController` names.
//
// **The engine owns the tick and the rows; the module owns the policy.** Every
// fixed tick the authority builds one step frame per character (pose,
// velocity, ground facts, intent, state, tuning), calls the module's
// `Step(ctx)` through the world's Luau runtime, and commits what it staged:
// transform, velocity, ground facts, facing and state, together. `ctx:Move`
// is `physics::MoveCharacter`. After the commit `Animate(ctx)` runs. A
// predicting client calls the same `Step` on a copy of its own character, with
// `Predicting` set and nothing committed, and then `Animate` once on the newest
// predicted state, which drives tracks the client loaded itself. There is no
// C++ fallback: with no module bound, characters do not move.
//
// This file is VM-neutral. The Luau half (`ctx` as a table, the cached module
// functions) is `scriptluau`'s `LuauCharacterController.cpp`.
//
// @tier L9 · shared
// @since v0.26

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/physics/MoveCharacter.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Fidelity.hpp>
#include <engine/scene/characters/Intent.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	class Scheduler;
}

namespace engine::scene {
	struct Collider;
}

namespace engine::script {
	class Runtime;

	// How much `Humanoid.ExternalVelocity` keeps per second: a knock fades to a
	// tenth of itself in a second.
	inline constexpr float EXTERNAL_VELOCITY_DECAY = 0.1f;

	// The most ticks one step covers. A character promoted after a long
	// dormant spell catches up at most this much.
	inline constexpr uint32_t MAXIMUM_STEP_TICKS = 8;

	// Unacknowledged inputs a predicting client replays after an authoritative
	// update. Past this it snaps to the authority instead.
	inline constexpr size_t PREDICTION_REPLAY_WINDOW = 32;

	// The water a character is in, or could reach. Heights are in metres along its up.
	struct CharacterWater {
		// The surface over the middle of the capsule, waves included. Less than zero when the
		// middle is out of the water.
		float Height = 0.0f;
		// From the surface at rest to the bed.
		float Depth = 0.0f;
		// How the water moves at the place the surface is at when it swims, and which way the
		// surface faces.
		//@{
		core::Vector3 Velocity;
		core::Vector3 Normal{0.0f, 1.0f, 0.0f};
		//@}
	};

	// The share of the capsule's half height that is under water when a character floats, counted
	// from its middle. `Motor.FloatLine` starts out as the same.
	inline constexpr float SWIM_FLOAT_LINE = 0.4f;

	// One character's step: what `ctx` shows the module, and what the module
	// staged through it. Built by the engine, read and written by the VM's
	// `ctx` methods, committed (or, when predicting, copied back) after.
	struct CharacterStepFrame {
		ecs::Store *World = nullptr;
		ecs::Entity Humanoid;
		ecs::Entity Root;
		ecs::Entity Model;
		// arch-waiver ecs-copy: the root's collider for this step's sweeps, read
		// from the store when the frame is built and never kept past it.
		const scene::Collider *Collider = nullptr;

		// `ctx.CFrame`, `Velocity`, `Grounded`, `GroundNormal`: the start of
		// the tick, then the last `ctx:Move`'s answer.
		core::CFrame Frame;
		core::Vector3 Velocity;
		core::Vector3 GroundNormal{0.0f, 1.0f, 0.0f};
		ecs::Entity GroundEntity;
		bool Grounded = false;

		core::Vector3 ExternalVelocity;
		scene::IntentCommand Intent;
		// arch-waiver ecs-copy: the step's working copy of the state row; the
		// engine commits it on the authority or copies it back when predicting.
		scene::CharacterState State;
		// arch-waiver ecs-copy: the tuning `ctx` shows, copied per step so the
		// module reads one consistent value set; nothing writes it back.
		scene::Humanoid Tuning;
		// What pulls it, along whichever way that is.
		core::Vector3 Gravity{0.0f, -9.81f, 0.0f};
		// Which way it stands, and the turn from +Y to that. `OwnUp` says that this is
		// not simply +Y, for ever: it stands on a round body or under a
		// `GravityController`.
		//@{
		bool OwnUp = false;
		core::Vector3 Up{0.0f, 1.0f, 0.0f};
		core::CFrame Upright;
		//@}
		core::Vector3 RootMotion;
		float RootMotionYaw = 0.0f;
		// The ticks since this character's last step times the fixed delta.
		float DeltaTime = 0.0f;
		bool Predicting = false;
		// `ctx.Tier`. Prediction always steps at Full.
		// arch-waiver ecs-copy: the tier `CharacterFidelity` held when the frame
		// was built, shown to the module for this step only.
		scene::SimulationTier Tier = scene::SimulationTier::Full;

		// `ctx.Water`: nothing for one that may not swim, and where no water could reach it.
		std::optional<CharacterWater> Water;

		// What the module staged. `StagedState` invalid keeps the state.
		core::Name StagedState;
		std::optional<core::Vector3> StagedFacing;

		// The Climbable surface the last move pushed into, for the commit.
		ecs::Entity Climbed;

		// How many `ctx:Move` calls the step made, and the last one's answer.
		uint32_t Moves = 0;
		physics::CharacterMoveResult Last;

		// The velocity the last `ctx:Move` asked for, before it was resolved:
		// what pushes a dynamic body it walked into.
		core::Vector3 LastRequested;

		// Sweeps the capsule by `velocity * DeltaTime` from the current pose
		// and adopts the result. What `ctx:Move` calls.
		const physics::CharacterMoveResult &Move(const core::Vector3 &velocity);

		// Stages `direction`'s level heading as the facing; a zero direction
		// is ignored. Said as the module says it (`Told`). What `ctx:Face` calls.
		void Face(const core::Vector3 &direction);

		// A direction or a velocity of the world as the module sees it, and back. **To the
		// module +Y is always up**, so one controller walks floors, walls and planets.
		//@{
		core::Vector3 Told(const core::Vector3 &world) const;
		core::Vector3 Meant(const core::Vector3 &told) const;
		//@}

		// Metres from the middle of the capsule to its end, and to its side.
		//@{
		float HalfHeight() const;
		float Radius() const;
		//@}

		// The pose as the module sees it: the true place, turned as if up were +Y.
		core::CFrame ToldFrame() const;
	};

	// What `Animate(ctx)` reads, after the commit or the predicted step.
	struct CharacterAnimateFrame {
		ecs::Entity Humanoid;
		ecs::Entity Model;
		ecs::Entity Animator;
		core::Name State;
		float StateElapsed = 0.0f;
		// `ctx.CFrame`: the committed root, or the predicted one; absent for
		// a humanoid with no placed root. Both are told as `Step` is told them,
		// with +Y up.
		std::optional<core::CFrame> Frame;
		core::Vector3 Velocity;
		// `ctx.MoveDirection`, only while it swims: the way it wants to go, which a current does
		// not carry it.
		std::optional<core::Vector3> MoveDirection;
		bool Grounded = false;
		// `ctx.Predicting`: a client animating its predicted copy.
		bool Predicting = false;
		// The ticks the matching step covered times the fixed delta.
		float DeltaTime = 0.0f;
		scene::SimulationTier Tier = scene::SimulationTier::Full;
	};

	// One runtime's binding state: which module is bound, against which
	// sources, and which errors were already reported. Owned by the runtime
	// whose `Luau()` holds the bound functions (`Runtime::CharacterController`),
	// so it lives and dies with them; the step systems and the client's
	// prediction reach it through that runtime.
	class CharacterControllerBinding {
	  public:
		explicit CharacterControllerBinding(Runtime &runtime);

		// The owning runtime's Luau runtime, or null when it has none.
		Runtime *Luau() const;

		// Binds the module `StarterPlayer.CharacterController` names when it,
		// or the source of any module under its `PlayerModule`, changed since
		// the last call. Cheap when nothing did.
		//
		// @return Whether a `Step` is bound.
		bool Refresh(ecs::Store &store);

		// Runs the bound `Step` on `frame`. A failure leaves `frame`'s staged
		// output meaningless and is reported once per binding revision.
		//
		// @return Whether `Step` returned normally.
		bool Step(CharacterStepFrame &frame);

		// Runs the bound `Animate`, when there is one. A failure is reported
		// once per binding revision.
		//
		// @return False when nothing is bound or `Animate` raised.
		bool Animate(const CharacterAnimateFrame &frame);

		// Drops what the runtime keeps for characters no longer stepped.
		void Forget(ecs::Store &store);

		// Turns on the double-run purity check: every authority `Step` runs
		// twice on copies of one frame and a difference in staged output is
		// reported once per revision. Off by default; costs a second `Step`.
		bool CheckPurity = false;

		// Moves on every rebind, so errors are reported once per revision.
		uint32_t Revision() const {
			return BoundRevision;
		}

		// The last binding or step error, for tests and panels.
		const std::string &LastError() const {
			return Error;
		}

	  private:
		void Report(const std::string &message);

		Runtime &Owner;
		ecs::Entity Module;
		uint64_t Fingerprint = 0;
		uint32_t BoundRevision = 0;
		uint32_t ReportedRevision = 0;
		bool Bound = false;
		bool Checked = false;
		std::string Error;
		// Source key per module under the bound `PlayerModule`, as bound.
		std::unordered_map<uint64_t, uint32_t> Sources;
		// Humanoids `Animate` has seen, to release their graph tables.
		std::vector<ecs::Entity> Animated;
	};

	// Which runtime steps a world's characters, so the client's prediction
	// finds the binding the world's own systems use. A world resource holding
	// no pointer that outlives the runtime; snapshots restore it empty and
	// `character.step` sets it again on its next tick.
	struct CharacterControllerHost {
		std::weak_ptr<Runtime> Owner;
	};

	// Registers `script.CharacterControllerHost`. Called by
	// `RegisterScriptComponents`.
	void RegisterCharacterControllerComponents();

	// Names `runtime` as `store`'s character controller and returns its
	// binding. `InstallCharacterController` does this every tick; a host that
	// predicts but never steps (a client's replica in a test) calls it itself.
	CharacterControllerBinding &
	PublishCharacterController(ecs::Store &store, const std::shared_ptr<Runtime> &runtime);

	// The runtime `store` names as its character controller, or null.
	std::shared_ptr<Runtime> CharacterControllerOf(const ecs::Store &store);

	// Installs `character.tier`, `character.step` and `character.animate` for
	// `runtime`'s world over `runtime`'s binding.
	//
	// `character.tier` (`scene::UpdateCharacterFidelity`) runs first and
	// decides each character's tier.
	//
	// `character.step` (PreSimulation, after intent is applied and before the
	// physics step) runs on a world that owns its rows; a replica leaves
	// stepping to its authority and only predicts. `character.animate` follows
	// it and never runs in a replica; a predicting client animates through
	// `AnimatePredictedCharacter` instead.
	//
	// @param store     The world.
	// @param scheduler Its systems.
	// @param runtime   The runtime `game::StartWorldScripts` made; its
	//                  `Luau()` runs the module.
	void InstallCharacterController(
		ecs::Store &store, ecs::Scheduler &scheduler, const std::shared_ptr<Runtime> &runtime
	);

	// One authority step for every due character: build, `Step`, commit. What
	// `character.step` runs. With no `Step` bound (no module named, or one
	// that does not load) a character still falls: its level velocity is
	// dropped and gravity carries it down through the same sweep and commit,
	// so a world without the default player scripts does not leave bodies
	// hanging in the air. A `Dormant` character falls the same way instead of
	// stepping.
	//
	// A character with a `scene::CharacterFidelity` row steps when
	// `scene::StepTicksDue` says so, covering the ticks since its last step
	// (at most `MAXIMUM_STEP_TICKS`); one without steps every tick.
	//
	// @return How many characters stepped.
	size_t StepCharacters(ecs::Store &store, CharacterControllerBinding &binding);

	// `Animate` for every character stepped this tick, never a `Dormant` one,
	// with the step's `DeltaTime` and tier. What `character.animate` runs.
	size_t AnimateCharacters(ecs::Store &store, CharacterControllerBinding &binding);

	// Which of `Humanoid`'s per-state signals one committed change fires,
	// beside `StateChanged`. Decided once here so both VMs' pumps agree.
	struct CharacterStateSignals {
		bool Died = false;
		bool EnteredJumping = false;
		bool LeftJumping = false;
		bool EnteredFreefall = false;
		bool LeftFreefall = false;
		bool EnteredPlatformStand = false;
		bool LeftPlatformStand = false;
		bool Running = false;
		float RunningSpeed = 0.0f;
	};

	// The signals `event` fires: `Died` entering `Dead`, `Jumping` and
	// `FreeFalling` and `PlatformStanding` with true entering and false leaving
	// their state, and `Running` with the speed entering `Running` or with zero entering `Idle`
	// from it.
	CharacterStateSignals CharacterStateSignalsOf(const scene::CharacterStateEvent &event);

	// A predicted copy of one character: what a client carries between its
	// own inputs.
	struct PredictedCharacter {
		core::CFrame Frame;
		core::Vector3 Velocity;
		core::Vector3 Angular;
		scene::Humanoid Humanoid;
		scene::CharacterState State;
		// Whether the authority has this platform standing body asleep: it lies
		// where it is until something changes.
		bool Resting = false;
		// The seconds the authority takes its waves at when it makes this step, as
		// `water::WaterSeconds` has them there. Less than zero is this world's own now.
		double WaterSeconds = -1.0;
		// Whether the last step asked about water, so that its answer hangs on `WaterSeconds`.
		bool ByWater = false;
	};

	// Advances `character` by one input with the bound `Step`, `Predicting`
	// set, against this world's colliders. Nothing in the store is written. A
	// platform standing copy falls and tumbles instead (`physics::StepPlatformBody`),
	// let go and stood up on the input that asks for it.
	//
	// @param store     The replica.
	// @param root      The character's root, never its own obstacle. A root with
	//                  no collider (one held for the camera) moves as the R6
	//                  capsule.
	// @param character The predicted copy, advanced.
	// @param intent    The input, as the authority's intent row will hold it.
	// @param seconds   The input's step.
	// @return False when nothing is bound or `Step` failed; `character` is then
	//         unchanged.
	bool PredictCharacter(
		ecs::Store &store,
		ecs::Entity root,
		PredictedCharacter &character,
		const scene::IntentCommand &intent,
		float seconds
	);

	// Runs the bound `Animate` once on a predicted copy, `Predicting` set: what
	// a client calls after its newest predicted `Step`, never per replayed
	// input. The graph it drives loads its own tracks there (`LoadAnimation`
	// on a replica makes client-local rows), so the authority's rows are never
	// written; the replica's clock advances those tracks and fires their
	// markers, and the sampler draws them in place of the authority's tracks
	// of the same clips.
	//
	// @param store     The replica.
	// @param humanoid  The predicted character's `Humanoid`.
	// @param character The newest predicted copy.
	// @param seconds   The step that produced it; zero when nothing advanced.
	// @return False when nothing is bound, the humanoid has no `Animator`, or
	//         `Animate` failed.
	bool AnimatePredictedCharacter(
		ecs::Store &store, ecs::Entity humanoid, const PredictedCharacter &character, float seconds
	);
}
