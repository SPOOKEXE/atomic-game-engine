#pragma once

// Which state a character is in, as a row the bound Luau controller decides
// and the engine stores, saves and replicates.
//
// **The engine holds the fact and never the policy.** `CharacterController.States`
// picks the state each tick through `ctx:SetState`; the step commits it here
// with the movement. `Humanoid:ChangeState` and `SetStateEnabled` only queue a
// request or flip a flag that the policy reads next tick. A state is a stable
// name, so a game's own states ("Sliding", "Stunned") round-trip like the
// built-in ones.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// How many `ChangeState` requests wait for the next step. A further request
	// is refused rather than displacing one already queued.
	inline constexpr size_t MAXIMUM_STATE_REQUESTS = 4;

	// The state of a character without health.
	inline constexpr std::string_view DEAD_STATE = "Dead";

	// How many state names `SetStateEnabled(name, false)` can hold disabled.
	inline constexpr size_t MAXIMUM_DISABLED_STATES = 8;

	// The state a character starts in before its first step commits one.
	inline constexpr std::string_view INITIAL_CHARACTER_STATE = "Idle";

	// A character's committed state, on the `Humanoid`.
	//
	// @since v0.26
	struct CharacterState {
		// The current state.
		core::Name Name{INITIAL_CHARACTER_STATE};

		// The state before it.
		core::Name Previous;

		// Pending `Humanoid:ChangeState` requests, oldest first. The step hands
		// them to the policy and clears every one it handed over.
		core::Name Requests[MAXIMUM_STATE_REQUESTS] = {};

		// States `SetStateEnabled(name, false)` turned off.
		core::Name Disabled[MAXIMUM_DISABLED_STATES] = {};

		// Seconds in the current state, accumulated from the fixed tick.
		float Elapsed = 0.0f;

		// Moves on every change of `Name`.
		uint32_t Revision = 0;

		// How many of `Requests` are in use.
		uint8_t RequestCount = 0;

		// How many of `Disabled` are in use.
		uint8_t DisabledCount = 0;

		// Explicit padding, so the object representation holds no unnamed bytes.
		uint8_t Reserved[2] = {};
	};

	// One committed state change, for `Humanoid.StateChanged` and the events
	// beside it.
	struct CharacterStateEvent {
		// Increases by one per event over the life of the world.
		uint64_t Sequence = 0;

		// The `Humanoid` whose state changed.
		ecs::Entity Humanoid;

		// The state left and the state entered.
		core::Name From;
		core::Name To;

		// Horizontal speed at the commit, for `Humanoid.Running`.
		float Speed = 0.0f;
	};

	// The state changes of the last two steps, as a world resource, never saved.
	// Each runtime reads it with a cursor after the barrier, so each sees every
	// change once, those a seat, a ragdoll or a platform stand commits after the
	// barrier on the tick after.
	struct CharacterStateEvents {
		// Changes kept per tick; later ones are counted in `Dropped`.
		static constexpr size_t MAXIMUM_PER_TICK = 4096;

		std::vector<CharacterStateEvent> Log;
		uint64_t NextSequence = 1;
		// The first sequence of the step under way.
		uint64_t StepSequence = 1;
		uint64_t Dropped = 0;
	};

	// The committed state name of `humanoid`, or `INITIAL_CHARACTER_STATE` for a
	// humanoid with no row yet.
	core::Name CharacterStateOf(const ecs::Store &store, ecs::Entity humanoid);

	// Queues a request for the policy to enter `state` on the next step. The
	// authority's call. Refused for an invalid name, a full queue, or a name
	// already queued. `PlatformStanding` is not queued: it sets
	// `Humanoid::PlatformStand`, and any other enabled state clears it.
	//
	// @return Whether the request was taken.
	bool RequestCharacterState(ecs::Store &store, ecs::Entity humanoid, core::Name state);

	// Turns `state` on or off for the policy. Re-enabling removes it from the
	// set; disabling a name already disabled, or one past the set's capacity,
	// changes nothing.
	//
	// @return Whether the set now says what was asked.
	bool SetCharacterStateEnabled(ecs::Store &store, ecs::Entity humanoid, core::Name state, bool enabled);

	// Whether `state` is enabled for `humanoid`. Everything is, until disabled.
	bool CharacterStateEnabled(const ecs::Store &store, ecs::Entity humanoid, core::Name state);

	// Commits one step's state for `humanoid`: a different `next` moves
	// `Previous`, resets `Elapsed`, bumps `Revision` and logs an event;
	// the same state adds `seconds` to `Elapsed`. The first `consumedRequests`
	// requests, the ones the step handed the policy, are removed either way.
	// Adds the row when the humanoid has none.
	//
	// @param speed Horizontal speed at the commit, carried on the event.
	void CommitCharacterState(
		ecs::Store &store,
		ecs::Entity humanoid,
		core::Name next,
		float seconds,
		size_t consumedRequests,
		float speed
	);

	// Logs a change to the state `humanoid` has now, for a row that was written by somebody
	// else than its step: a copy of a character in another shard. No event when `from` is that
	// state.
	void NoteCharacterState(ecs::Store &store, ecs::Entity humanoid, core::Name from, float speed);

	// Drops the events from before the last step; the step calls it once per tick
	// before it commits.
	void BeginCharacterStateTick(ecs::Store &store);

	// What one reader has heard of the state changes.
	struct CharacterStateCursor {
		// The next `CharacterStateEvents` sequence not read.
		uint64_t Sequence = 0;

		// On a replica, the state each humanoid was in at the last read.
		std::unordered_map<ecs::Entity, core::Name> Seen;
	};

	// The events with a sequence at or after the cursor's, which then moves
	// past the newest.
	//
	// A replica commits no states of its own to log. There the events are the
	// humanoids whose adopted state differs from the last read, with
	// `WalkSpeed` as the speed and `Sequence` 0. The first read of a humanoid
	// gives no event.
	std::vector<CharacterStateEvent>
	TakeCharacterStateEvents(ecs::Store &store, CharacterStateCursor &cursor);
}
