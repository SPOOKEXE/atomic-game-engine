#pragma once

// Where one reader of `StreamingEvents` has got to.
//
// Its own header because every script runtime holds one by value.
//
// @tier L7 · shared

#include <cstdint>
#include <limits>

namespace engine::scene {

	// A new reader hears only what happens after its first look.
	struct StreamingEventCursor {
		// The next event, or the maximum before the first look.
		uint64_t Next = std::numeric_limits<uint64_t>::max();
		// The last `PressureChanges` seen.
		uint32_t Pressure = 0;
	};
}
