#pragma once

// How long a thread stood ready to run while every core was busy with others.
//
// Work that loses its core in the middle looks slow and is not: the scope that happened
// to be open grows by some milliseconds, and in the next frame it is another one. The
// frame graph asks here, so it can draw that time as what it is.
//
// @tier L0 · shared

#include <cstdint>
#include <string_view>

namespace engine::core {

	// What the frame graph calls this time, in the category `Idle`.
	//
	// @since v0.28
	inline constexpr std::string_view CORE_WAIT_SPAN = "waiting for a core";

	// Nanoseconds the calling thread has waited for a core since it began. Only Linux
	// says so, and zero comes back everywhere else.
	//
	// @since v0.28
	uint64_t CoreWaitNanoseconds();

	// Whether `FrameGraph` adds a `CORE_WAIT_SPAN` below a scope that lost its core.
	// Off by default, so a test's span count does not depend on the load of the machine.
	//
	// @since v0.28
	void SetCoreWaitsRecorded(bool recorded);
}
