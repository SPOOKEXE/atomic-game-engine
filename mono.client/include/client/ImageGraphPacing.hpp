#pragma once

#include <chrono>
#include <cstdint>

namespace client {
	// When a client's loop next looks through its image graphs. The loop turns more
	// often than it draws, and a graph can only show in the next drawn frame.
	//
	// The look is the first turn after a drawn frame, not the last before the next one:
	// a graph a script changes between two turns shows one frame later.
	struct ImageGraphPacing {
		using Clock = std::chrono::steady_clock;

		// The wait while no frame is drawn, so that a refused graph is still tried
		// again and a graph worked in slices still moves on.
		static constexpr std::chrono::milliseconds UNDRAWN{8};

		// Answers true once for each drawn frame, and once for each `UNDRAWN` without one.
		// @param frame The number of frames drawn so far
		// @param now The time of this turn
		// @return Whether to look through the graphs on this turn
		bool Due(int64_t frame, Clock::time_point now) {
			if (frame == Frame && now - At < UNDRAWN) return false;
			Frame = frame;
			At = now;
			return true;
		}

	  private:
		int64_t Frame = -1;
		Clock::time_point At{};
	};
}
