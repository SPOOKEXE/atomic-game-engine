#pragma once

// What a character is being asked to do, and who is allowed to ask.
//
// `CharacterIntent` is the one gameplay input a character's step consumes. It
// lives on the `Humanoid`, is runtime only (never in a place file, never on the
// wire: a client sends `game::MoveInput` instead) and is written through a
// driver lease. A lease names one driver kind and a holder, and its generation
// moves on every acquire and release, so a token from an earlier lease is
// refused rather than racing the current driver.
//
// The row is created at the write door (`AcquireDriver`, `WriteIntent`, the
// possession grant). A humanoid with no row reads as neutral with no driver.
//
// @tier L7 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstdint>
#include <optional>
#include <string_view>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// Who holds a character's lease.
	//
	// The names cross to scripts as text (`CharacterService:GetDriver`), never as
	// the number.
	//
	// @since v0.26
	enum class DriverKind : uint8_t {
		// Nobody. Intent reads as neutral.
		None = 0,
		// A player possessing the character. Granted only by the possession
		// transaction in `Characters.hpp`.
		Player = 1,
		// A game script, explicitly or through `Humanoid:Move` and `Humanoid.Jump`.
		Script = 2,
		// An AI controller.
		Bot = 3,
		// Recorded intent being played back.
		Replay = 4,
	};

	// How long a player's intent stands without a fresh input, in seconds.
	//
	// A client sends one move per tick, so a quarter second is about fifteen
	// missed inputs at sixty hertz: long enough to ride out ordinary loss and
	// jitter, short enough that a dropped connection does not walk the body off
	// a ledge. Converted to ticks against the fixed delta, like a respawn.
	inline constexpr float PLAYER_INTENT_EXPIRY_SECONDS = 0.25f;

	// The intent row on a `Humanoid`.
	//
	// Widest first with explicit padding: the object representation is what a
	// snapshot writes, so it must hold no uninitialised bytes.
	//
	// @since v0.26
	struct CharacterIntent {
		// The lease holder: the `Player`, the script that asked, or the character
		// itself when `UpdateCadenceService` steers it. Null for a lease nobody put
		// a name to, such as the one `Humanoid:Move` takes.
		ecs::Entity Holder;

		// The tick this intent was last written, for player expiry.
		uint64_t WrittenTick = 0;

		// Desired world-space direction, length at most one.
		core::Vector3 MoveDirection;

		// Desired facing, zero when the body faces its walk.
		core::Vector3 FacingDirection;

		// Counts writes under the current lease. A player write carries its
		// input tick instead.
		uint32_t Sequence = 0;

		// Moves on every acquire and release. A token is this number.
		uint32_t Generation = 0;

		// Who holds the lease.
		DriverKind Kind = DriverKind::None;

		// A jump request, latched until the step consumes it.
		bool Jump = false;

		// Explicit padding.
		uint8_t Reserved[6] = {};
	};

	// The intent a step acts on: the row after its lease and expiry are applied.
	//
	// @since v0.26
	struct IntentCommand {
		// Where to walk, length at most one.
		core::Vector3 Move;

		// Where to face, zero when the body faces its walk.
		core::Vector3 Facing;

		// Whether to jump this tick.
		bool Jump = false;
	};

	// The name a script sees for a driver kind ("None", "Player", "Script",
	// "Bot", "Replay").
	std::string_view DescribeDriverKind(DriverKind kind);

	// Parses a script-facing kind name. Unknown names answer nothing.
	std::optional<DriverKind> ParseDriverKind(std::string_view name);

	// The lease kind currently held on `humanoid`, `None` when it has no row.
	DriverKind DriverOf(const ecs::Store &store, ecs::Entity humanoid);

	// Takes the lease on `humanoid` for `kind` and `holder`.
	//
	// Granted when nobody holds it, when the same kind and holder already do (the
	// old token goes stale), when the holder is gone, or when a lease of this kind
	// has no holder. So give a holder: two bots without one take the character from
	// each other. Refused when another driver holds it, for a
	// `Player` kind (only the possession transaction grants those), on a replica,
	// and for anything that is not a live humanoid. Granting writes neutral
	// intent.
	//
	// @return The new generation, which is the token, or zero when refused.
	uint32_t AcquireDriver(ecs::Store &store, ecs::Entity humanoid, DriverKind kind, ecs::Entity holder);

	// Gives the lease back and writes neutral intent. A stale or unknown
	// generation does nothing.
	//
	// @return `true` when `generation` was the current lease and is now released.
	bool ReleaseDriver(ecs::Store &store, ecs::Entity humanoid, uint32_t generation);

	// Writes intent under the lease `generation` names.
	//
	// The move is normalised when longer than one, and a non-finite move or
	// facing is refused. The jump is latched: `true` stays until the step
	// consumes it, `false` does not clear a pending one.
	//
	// @return `false` for a stale generation, a released lease, bad numbers or
	//         a replica.
	bool WriteIntent(
		ecs::Store &store,
		ecs::Entity humanoid,
		uint32_t generation,
		const core::Vector3 &move,
		bool jump,
		const core::Vector3 &facing = {}
	);

	// The lease a script's `Humanoid:Move` or `Humanoid.Jump` writes through: the
	// held `Script` lease, or a new one when nobody holds the humanoid.
	//
	// @param script The script that asks. One that took the lease by name keeps
	//        other scripts out. Null where nobody knows who asks, as in a property
	//        write, which then goes through any script's lease.
	// @return The generation to write with, or zero when another driver holds
	//         it or this is a replica.
	uint32_t
	ImplicitScriptDriver(ecs::Store &store, ecs::Entity humanoid, ecs::Entity script = ecs::NULL_ENTITY);

	// The generation of the `Player` lease `player` holds on `humanoid`, or zero
	// when it holds none. A host writes a player's input with this.
	uint32_t PlayerDriverOf(const ecs::Store &store, ecs::Entity humanoid, ecs::Entity player);

	// What the step should do for `humanoid` this tick: the row with a lapsed
	// player intent read as neutral movement. A missing row is neutral, and so
	// is a released one, because releasing writes neutral intent.
	IntentCommand CommandOf(const ecs::Store &store, ecs::Entity humanoid);

	// Clears a latched jump after a step has acted on it.
	void ConsumeJump(ecs::Store &store, ecs::Entity humanoid);
}
