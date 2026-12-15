#pragma once

// Which parts were pushed past what they stand.
//
// A part with a `scene::BreakLimits` is measured each step against what touches
// it and what is jointed to it. Going past a limit makes one report. Physics
// itself changes nothing for it: `ApplyDestruction`, the system that breaks
// pieces off their `BreakGroup`, is one reader, and scripts are another.
//
// Only Workspace is measured. A world with no `BreakLimits` pays one count.
//
// @tier L8 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <cstdint>
#include <span>

namespace engine::ecs {
	class Store;
}

namespace engine::physics {

	// @since v0.27
	enum class BreakReportKind : uint8_t {
		// One other part pushed harder than `BreakLimits::Impulse`. Once per
		// crossing, as `ContactReportKind::Impact`.
		Impact,
		// The force on the part stayed at `BreakLimits::Stress` for
		// `BreakLimits::StressSeconds`. Once until it drops below.
		Stress,
	};

	inline constexpr size_t BREAK_REPORT_KIND_COUNT = 2;

	// How many reports one world tick may hold. Past it a report is dropped and
	// counted, and its part is told again while it stays past the limit.
	inline constexpr size_t MAXIMUM_BREAK_REPORTS = 1024;

	// One part that went past a limit. `Stress` has no other part, place,
	// direction, speed or energy.
	//
	// @since v0.27
	struct BreakReport {
		ecs::Entity Part;
		// What struck it. May be gone by the time this is read.
		ecs::Entity Other;
		BreakReportKind Kind = BreakReportKind::Impact;

		// The deepest contact point, in world space, and the way the push went.
		//@{
		core::Vector3 Point;
		core::Vector3 Normal;
		//@}

		// Newton seconds over the step.
		float Impulse = 0.0f;
		// How fast the two met, in metres per second, and the energy that motion
		// held, in joules. An immovable side counts as infinitely heavy.
		//@{
		float Speed = 0.0f;
		float Energy = 0.0f;
		//@}

		// Newtons, and the seconds it had lasted. `Stress` only.
		//@{
		float Force = 0.0f;
		float Seconds = 0.0f;
		//@}

		// The world tick, and which physics step of it, from zero.
		uint64_t Tick = 0;
		uint32_t Step = 0;
	};

	// This world tick's reports: by step, impacts in pair order, then stress by
	// part. A `scene::FallenPiece` has broken already and reports nothing. Valid
	// until the next physics step.
	std::span<const BreakReport> BreakReports(const ecs::Store &store);

	// The same for the last tick that stepped, whichever it was, for a reader
	// that runs before physics in its tick. `BreakReport::Tick` says which.
	std::span<const BreakReport> LatestBreakReports(const ecs::Store &store);

	// How many reports did not fit their tick, over the world's life.
	uint64_t DroppedBreakReports(const ecs::Store &store);

	// Breaks each reported part off its nearest `BreakGroup`, when that group is
	// `Automatic`, and goes on with what waits from earlier ticks
	// (`scene::SettleBreakGroups`). A piece knocked loose leaves with the push it
	// got, no faster than what struck it.
	//
	// Runs after the tick's last physics step, so a step never reads a world that
	// is changing. Does nothing on a replica: the server's breaks arrive as any
	// other change.
	void ApplyDestruction(ecs::Store &store);
}
