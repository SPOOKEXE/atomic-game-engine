#pragma once

// Where one streaming cell has got to, and what may happen to it next.
//
// The machine is data: `Advance` refuses an edge that is not listed, so no
// caller can skip a step. Every step moves the revision, and a completion
// carrying an older revision is dropped. That is what makes a cancelled fetch
// or a late worker harmless without stopping it at the right instruction.
//
// @tier L4 · shared

#include <cstdint>
#include <string_view>

namespace engine::world {

	// What a cell holds right now.
	enum class CellState : uint8_t {
		// No request and no decoded payload.
		Absent,
		// A named delivery request is pending.
		Requested,
		// Verified bytes are being parsed into a checked description.
		Preparing,
		// A complete checked description waits for a publication barrier.
		Staged,
		// The cell's entities are live.
		Active,
		// Demand has ended and the grace window is running.
		Cooling,
		// The owners of its resources are releasing them at this barrier.
		Evicting,
		// The last request failed. See `CellFailure`.
		Failed,
	};

	// Returns a stable, human-readable name for a cell state.
	const char *Describe(CellState state);

	// Whether the machine has an edge from one state to another.
	bool CanAdvance(CellState from, CellState to);

	// One cell's state and how many steps it has taken.
	struct CellLifecycle {
		// Where the cell is.
		CellState State = CellState::Absent;
		// Moved by every step and never reset.
		uint64_t Revision = 0;

		// Takes one step.
		//
		// @return `false`, changing nothing, when the machine has no such edge.
		bool Advance(CellState to);
	};

	// Why a cell could not be loaded.
	enum class CellFailure : uint8_t {
		None,
		// Transient: worth another attempt.
		SourceFailed,
		Cancelled,
		OverBudget,
		DependencyPending,
		// Permanent for this catalogue: the same bytes fail the same way.
		UnknownContent,
		RootMismatch,
		Malformed,
		UnsupportedVersion,
		WrongCell,
		OverLimit,
		DependencyFailed,
		PublicationRefused,
	};

	// Returns a stable, human-readable name for a failure.
	const char *Describe(CellFailure failure);

	// Whether another attempt against the same catalogue can succeed.
	bool IsTransient(CellFailure failure);

	// How a failed cell is tried again.
	struct CellRetryPolicy {
		// Ticks before the second attempt. Doubles with each one after it.
		uint32_t BaseTicks = 30;
		// The longest wait between attempts, before jitter.
		uint32_t MaximumTicks = 1'800;
		// Attempts in all before the cell stays failed.
		uint32_t MaximumAttempts = 8;
	};

	// Ticks to wait after `attempts` failures.
	//
	// The jitter comes from the cell's name, so a crowd of cells that failed
	// together does not return together and a replay still sees the same ticks.
	//
	// @return Zero when no attempt is left.
	uint64_t RetryDelayTicks(const CellRetryPolicy &policy, std::string_view cellName, uint32_t attempts);
}
