#pragma once

// How long the calling thread has run on a processor, without the time it was
// ready and had none.
//
// @tier L2 · shared

#include <cstdint>

namespace engine::parallel {
	// Reads the calling thread's processor time. Windows counts it in scheduler
	// ticks of several milliseconds, so a short piece of work reads as zero there.
	//
	// @return Nanoseconds since the thread started, or zero where the system
	//         does not say.
	// @threadsafe
	// @since v0.28
	uint64_t ThreadCpuNanoseconds();
}
