#pragma once

// What every parallel dispatch did with the workers it was given.
//
// The frame graph records one thread, so a slow `jobs.join` looks the same
// whether the split was bad or the system had taken a worker off its processor.
// This counts the two apart, for each call site, over a whole run.
//
// Off, a dispatch pays one load and a range one branch. On, a range also reads
// the thread's processor clock twice, about half a microsecond, so read the
// figures of very short ranges with that in mind.
//
// @tier L2 · shared

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace engine::parallel {

	// One call site's dispatches, summed. Times are nanoseconds.
	struct DispatchOccupancy {
		// The function that dispatched, from the type of its body. Two bodies
		// that share a type share a row.
		std::string Site;

		// Dispatches the pool took, and those that ran whole on their caller
		// because they were short or found no worker idle.
		//@{
		uint64_t Pooled = 0;
		uint64_t Inline = 0;
		//@}
		// What the inline ones cost their caller.
		uint64_t InlineNanoseconds = 0;

		// From here down, pooled dispatches only.

		// How long the caller was in the dispatch.
		uint64_t WallNanoseconds = 0;
		// Work, summed over every thread that took a range.
		uint64_t BusyNanoseconds = 0;
		// The part of that for which the thread had no processor.
		uint64_t StolenNanoseconds = 0;
		// The busiest thread of each dispatch. Near `WallNanoseconds` with
		// `BusyNanoseconds` far below the whole pool's is a bad split.
		uint64_t LongestNanoseconds = 0;
		// How long the caller waited with nothing left to take.
		uint64_t JoinNanoseconds = 0;
		// The part of that for which the last range out had no processor: the
		// machine's fault and not the split's.
		uint64_t StallNanoseconds = 0;
		// Threads that took at least one range, summed over dispatches.
		uint64_t Participants = 0;
	};

	// Starts or stops counting. Starting forgets what was counted before.
	//
	// Not for use while another thread dispatches.
	void SetOccupancyTracking(bool enabled);

	// Forgets what was counted and starts the clock `OccupancyTable` reads again.
	// @threadsafe
	void ResetOccupancy();

	// Every call site seen since the last reset, the most caller time first.
	// @threadsafe
	std::vector<DispatchOccupancy> Occupancies();

	// The same as text: one line for each call site and one for the run, with
	// how much of it no dispatch covered.
	//
	// @param sites   The most call sites to list.
	// @param divisor What to divide the totals by, such as a tick count.
	// @threadsafe
	std::string OccupancyTable(size_t sites = 40, double divisor = 1.0);
}
