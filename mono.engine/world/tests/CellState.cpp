// The streaming cell state machine and its retry schedule.

#include <engine/testing/Suite.hpp>
#include <engine/world/CellState.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <string>

TEST_SUITE_ID("engine.world.cellstate")

using engine::world::CanAdvance;
using engine::world::CellFailure;
using engine::world::CellLifecycle;
using engine::world::CellRetryPolicy;
using engine::world::CellState;
using engine::world::RetryDelayTicks;

TEST_CASE("a cell takes every listed step and no other", "[world][streaming]") {
	constexpr std::array STATES{
		CellState::Absent,
		CellState::Requested,
		CellState::Preparing,
		CellState::Staged,
		CellState::Active,
		CellState::Cooling,
		CellState::Evicting,
		CellState::Failed,
	};
	// Row is where it is, column is where it goes, in the order above.
	constexpr std::array<const char *, 8> ALLOWED{
		".R......",
		"A.P....F",
		"A..S...F",
		"AR..L..F",
		".....C..",
		"....L.E.",
		"A....C..",
		"AR......",
	};
	for (size_t from = 0; from < STATES.size(); ++from) {
		for (size_t to = 0; to < STATES.size(); ++to) {
			const bool allowed = ALLOWED[from][to] != '.';
			INFO(Describe(STATES[from]) << " to " << Describe(STATES[to]));
			CHECK(CanAdvance(STATES[from], STATES[to]) == allowed);
			CellLifecycle cell{STATES[from], 41};
			CHECK(cell.Advance(STATES[to]) == allowed);
			CHECK(cell.State == (allowed ? STATES[to] : STATES[from]));
			CHECK(cell.Revision == (allowed ? 42u : 41u));
		}
	}

	// A full visit, and a completion issued before a cancel stays stale even
	// though the cell is back in the state it was issued from.
	CellLifecycle cell;
	REQUIRE(cell.Advance(CellState::Requested));
	const uint64_t issued = cell.Revision;
	REQUIRE(cell.Advance(CellState::Absent));
	REQUIRE(cell.Advance(CellState::Requested));
	CHECK(cell.State == CellState::Requested);
	CHECK(cell.Revision != issued);
}

TEST_CASE("a failed cell waits longer each time and then stops", "[world][streaming]") {
	const CellRetryPolicy policy{.BaseTicks = 10, .MaximumTicks = 100, .MaximumAttempts = 6};
	uint64_t floor = 10;
	bool spread = false;
	for (uint32_t attempt = 1; attempt < policy.MaximumAttempts; ++attempt) {
		const uint64_t delay = RetryDelayTicks(policy, "W/cell/0/0/0", attempt);
		CHECK(delay >= floor);
		CHECK(delay < floor + policy.BaseTicks);
		CHECK(delay == RetryDelayTicks(policy, "W/cell/0/0/0", attempt));
		spread = spread || delay != RetryDelayTicks(policy, "W/cell/0/0/1", attempt);
		floor = std::min<uint64_t>(floor * 2, policy.MaximumTicks);
	}
	CHECK(spread);
	CHECK(RetryDelayTicks(policy, "W/cell/0/0/0", policy.MaximumAttempts) == 0);
	CHECK(RetryDelayTicks(policy, "W/cell/0/0/0", 0) == 0);
	// A hostile policy cannot shift past the word.
	CHECK(RetryDelayTicks({.BaseTicks = 1, .MaximumTicks = 5, .MaximumAttempts = 1'000}, "c", 900) == 5);

	CHECK(IsTransient(CellFailure::SourceFailed));
	CHECK_FALSE(IsTransient(CellFailure::Malformed));
	CHECK_FALSE(IsTransient(CellFailure::RootMismatch));
}
