#pragma once

// How long the calling thread has run on a processor, without the time it was
// ready and had none.
//
// @tier L2 · shared

#include <cstdint>

namespace engine::parallel::platform {
	// Reads the calling thread's processor time.
	//
	// @return Nanoseconds since the thread started, or zero where the system
	//         does not say.
	// @threadsafe
	uint64_t ThreadCpuNanoseconds();
}
