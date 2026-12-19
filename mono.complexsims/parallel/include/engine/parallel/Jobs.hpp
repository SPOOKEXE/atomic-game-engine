#pragma once

// Lab shim for the engine's `engine/parallel/Jobs.hpp`: the same call shape,
// run serially on the calling thread. The copied solver gives the same bits
// on any worker count (deform/AGENTS.md in the engine), so serial changes its
// speed and nothing else.

#include <cstddef>
#include <functional>

namespace engine::parallel {

	class Jobs {
	  public:
		// Calls `body(0, count)` once: one share holding every item.
		static void
		For(size_t count, size_t grain, const std::function<void(size_t, size_t)> &body, size_t minimum = 0) {
			(void)grain;
			(void)minimum;
			if (count > 0) body(0, count);
		}

		static unsigned WorkerCount() {
			return 0;
		}

		static constexpr size_t DEFAULT_GRAIN = 4096;
	};
}
