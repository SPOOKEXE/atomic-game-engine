#pragma once

// Structures that come apart: pieces, what holds them up, and how many may fall.
//
// **The pieces are the parts below a `BreakGroup`, and the links are the enabled
// `WeldConstraint`s below it.** A weld from a piece to a part outside the group
// is a support. Standing pieces are anchored, so a whole structure costs the
// solver nothing until it is hit.
//
// Breaking a piece switches off its links and lets it go. What then has no path
// of links to a support falls too, still welded together. A group with no weld
// to the outside has no supports, so each of its pieces stands by itself.
//
// **This says how a structure comes apart and not why.** `physics` measures
// pushes against `BreakLimits` and reports them (`physics/BreakReport.hpp`),
// and its destruction system is one caller of `BreakPieces`. Scripts are another.
//
// Every count is bounded: `DestructionLimits` holds the host's.
//
// @tier L7 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <cstdint>
#include <span>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// The push a part stands before physics reports it broken. Zero for a limit
	// that is off. A part without the component reports nothing.
	//
	// @since v0.27
	struct BreakLimits {
		// Newton seconds between it and one other part, in one step.
		float Impulse = 0.0f;
		// Newtons from everything touching or jointed to it, held for
		// `StressSeconds`.
		float Stress = 0.0f;
		float StressSeconds = 0.0f;

		bool operator==(const BreakLimits &) const = default;
	};

	// How a `BreakGroup` answers its pieces' reports.
	//
	// @since v0.27
	struct BreakGroup {
		// Seconds a fallen piece stays in the world. Zero keeps it.
		float DebrisLifetime = 0.0f;
		// Fallen pieces this group may have at once. A piece past it is removed
		// instead of let go, so the hole still opens.
		int32_t MaximumDebris = 256;
		// Whether a piece over its limits breaks without a script asking.
		bool Automatic = true;
		// Pieces are waiting for the next tick's share of `PiecesPerTick`.
		bool Unsettled = false;
		// `Break` was asked for: nothing holds the rest up any more.
		bool Fallen = false;
		// Explicit padding: uninitialised bytes would reach a snapshot.
		uint8_t Reserved = 0;

		bool operator==(const BreakGroup &) const = default;
	};

	// A piece that fell.
	//
	// @since v0.27
	struct FallenPiece {
		ecs::Entity Group;
		// The world tick that removes it, or zero to stay.
		uint64_t Expires = 0;
	};

	// The host's limits on destruction, as a world resource. A world without one
	// has these.
	//
	// @since v0.27
	struct DestructionLimits {
		// The most a host may allow.
		//@{
		static constexpr uint32_t MAXIMUM_PIECES_PER_TICK = 4096;
		static constexpr uint32_t MAXIMUM_FALLEN_PIECES = 16384;
		static constexpr uint32_t MAXIMUM_GROUP_PIECES = 16384;
		static constexpr uint32_t MAXIMUM_GROUP_LINKS = 65536;
		//@}

		// Pieces one world lets go or removes in one tick. The rest wait.
		uint32_t PiecesPerTick = 256;
		// Fallen pieces one world may hold. Past it a piece is removed instead.
		uint32_t FallenPieces = 1024;
		// Pieces and links one group may have. A larger group does not break.
		uint32_t GroupPieces = 4096;
		uint32_t GroupLinks = 16384;

		bool operator==(const DestructionLimits &) const = default;
	};

	// Pieces `BakePieces` makes from one part, in all and along one axis.
	inline constexpr uint32_t MAXIMUM_BAKED_PIECES = 512;
	inline constexpr uint32_t MAXIMUM_BAKED_PIECES_PER_AXIS = 64;

	// A bound on destruction that the host hears about when it acts.
	//
	// @since v0.27
	enum class DestructionLimit : uint8_t {
		// `DestructionLimits` itself was given other values.
		Changed,
		// `GroupPieces` or `GroupLinks` refused a break.
		GroupSize,
		// `FallenPieces` removed pieces instead of letting them go.
		FallenPieces,
		// A group's own `BreakGroup::MaximumDebris` did.
		MaximumDebris,
		// `PiecesPerTick` left pieces for a later tick. They still fall.
		PiecesPerTick,
		// A tick had no room for more of physics' break reports.
		BreakReports,
	};

	inline constexpr size_t DESTRUCTION_LIMIT_COUNT = 6;

	// World seconds between two log lines about one limit in one world, so a
	// world writes at most `DESTRUCTION_LIMIT_COUNT` lines in that time whatever
	// its content does.
	inline constexpr double DESTRUCTION_RECORD_SECONDS = 10.0;

	// What one limit did since its last log line.
	struct DestructionRecord {
		// The group or part the limit acted on first. Null for `Changed`.
		ecs::Entity Subject;
		// Pieces, refused breaks, reports or changes.
		uint64_t Amount = 0;
		// The ticks it first and last acted.
		uint64_t First = 0;
		uint64_t Last = 0;
		// The tick its last line was written, when `Told`.
		uint64_t Written = 0;
		bool Told = false;
		// Others than `Subject` were acted on too.
		bool Others = false;
		// Explicit padding: uninitialised bytes would reach a snapshot.
		uint8_t Reserved[6] = {};
	};

	// What one world's destruction has done, as a world resource. Runtime only.
	//
	// @since v0.27
	struct DestructionState {
		// The tick `TickPieces` counts.
		uint64_t Tick = 0;
		uint32_t TickPieces = 0;
		uint32_t Reserved = 0;
		// Over the world's life.
		//@{
		// Pieces let go, pieces removed because no more could fall, pieces whose
		// time ran out, and breaks refused because the group was too large.
		uint64_t Released = 0;
		uint64_t Removed = 0;
		uint64_t Expired = 0;
		uint64_t Refused = 0;
		// Log lines written about limits.
		uint64_t Records = 0;
		//@}
		// The limits last seen, to tell when the host changes them.
		DestructionLimits Seen;
		// By `DestructionLimit`.
		DestructionRecord Limits[DESTRUCTION_LIMIT_COUNT];
	};

	// Counts what a limit did and logs it, at most one line per limit and world
	// every `DESTRUCTION_RECORD_SECONDS`. What falls between two lines is in the
	// next one, which `SettleBreakGroups` writes when its time comes. A line
	// names ids and never names, which content could choose.
	//
	// @param subject The group or part it acted on.
	// @param amount  How much it refused, removed, put off or dropped.
	void
	RecordDestructionLimit(ecs::Store &store, DestructionLimit limit, ecs::Entity subject, uint64_t amount);

	// What one `BreakPieces` did.
	struct BreakResult {
		size_t Released = 0;
		size_t Removed = 0;
		// The group is over `DestructionLimits` and was left as it was.
		bool Refused = false;
	};

	// Breaks `pieces` off their group and lets go what they held up.
	//
	// Work past the tick's share waits: the group is marked `Unsettled`, and
	// `SettleBreakGroups` goes on with it. Pieces go in entity id order, the
	// named ones first. A name that is not a piece of `group` is passed over.
	//
	// @param pieces May be empty, which only lets go what nothing holds up.
	BreakResult BreakPieces(ecs::Store &store, ecs::Entity group, std::span<const ecs::Entity> pieces);

	// Cuts a whole group loose from its supports and lets every piece go. Pieces
	// welded to each other fall together.
	//
	// @return The pieces let go this tick, or zero when `group` is not a
	//         BreakGroup or has no anchored parts.
	size_t ReleaseBreakGroup(ecs::Store &store, ecs::Entity group);

	// Goes on with every `Unsettled` group, removes the pieces whose time is up,
	// and logs a change of `DestructionLimits` and the records that are due. Run
	// once a tick, on the side that owns the world.
	void SettleBreakGroups(ecs::Store &store);

	// The nearest BreakGroup above `part`, or null.
	ecs::Entity BreakGroupOf(const ecs::Store &store, ecs::Entity part);

	// Replaces a box part with a grid of welded pieces that look and weigh the
	// same, under `group`. Each piece has the part's limits. The pieces against
	// `foundation` are welded to it; null leaves the group without supports.
	//
	// "Against" is the layer on the side of the part that faces `foundation`.
	//
	// @param divisions Pieces along the part's own axes, 1 to
	//        `MAXIMUM_BAKED_PIECES_PER_AXIS`.
	// @return The pieces made, or zero when the part is not a box, the group is
	//         no BreakGroup, a division is out of range, or the product is over
	//         `MAXIMUM_BAKED_PIECES`. Nothing changes then.
	size_t BakePieces(
		ecs::Store &store,
		ecs::Entity group,
		ecs::Entity part,
		const uint32_t (&divisions)[3],
		ecs::Entity foundation = {}
	);

	// This module's part of `RegisterSceneComponents`.
	void RegisterBreakComponents();
}
