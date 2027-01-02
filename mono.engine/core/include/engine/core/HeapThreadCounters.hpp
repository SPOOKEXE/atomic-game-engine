#pragma once

// What one thread has allocated and freed on the engine's heap.
//
// Apart from `HeapProfile.hpp` because one kind of reader wants it: something
// that measures a stretch of work on its own thread, twice, and subtracts. The
// process totals cannot answer that while other threads allocate.
//
// @tier L1 · shared

#include <cstdint>
#include <optional>

namespace engine::core {

	// Running totals of one thread. They only go up, and a block freed on
	// another thread than the one that made it counts there.
	//
	// @since v0.28
	struct HeapThreadCounters {
		// Bytes and blocks this thread allocated.
		//@{
		uint64_t AllocatedBytes = 0;
		uint64_t Allocations = 0;
		//@}

		// Bytes and blocks this thread freed.
		//@{
		uint64_t ReleasedBytes = 0;
		uint64_t Releases = 0;
		//@}
	};

	// The calling thread's counters.
	//
	// @return Nothing in a build without `MONO_HEAP_PROFILE`, so a reader says
	//         n/a rather than zero.
	// @since v0.28
	std::optional<HeapThreadCounters> ReadHeapThreadCounters();
}
