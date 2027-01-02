#pragma once

// Gives back what the arrays of a view kept from a busier time.
//
// An array that is filled anew each view keeps its room, so a steady scene allocates
// nothing. After one large scene that room is its peak for ever. This watches how much of
// each array is used, and once per period makes an array that needed less than half of its
// room as small as the most it needed.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <utility>
#include <vector>

namespace engine::render {

	class ScratchTrim {
	  public:
		// The frames one period lasts: five seconds at 60 a second.
		static constexpr uint64_t PERIOD_FRAMES = 300;
		// An array with no more room than this is left alone.
		static constexpr size_t KEPT_BYTES = 256 * 1024;

		// Starts a round. Every round offers the same arrays in the same order.
		void Begin(uint64_t frame) {
			Next = 0;
			Closing = frame - PeriodStart >= PERIOD_FRAMES;
			if (Closing) PeriodStart = frame;
		}

		// Notes how much of an array is used, and at the end of a period trims it. The
		// elements stay, and what points at them does not hold after this.
		template <typename T> void Offer(std::vector<T> &scratch) {
			if (Next == Peaks.size()) Peaks.push_back(0);
			size_t &peak = Peaks[Next++];
			peak = std::max(peak, scratch.size());
			if (!Closing) return;
			if (scratch.capacity() * sizeof(T) > KEPT_BYTES && scratch.capacity() / 2 > peak) {
				std::vector<T> fitted;
				fitted.reserve(peak);
				fitted.assign(
					std::make_move_iterator(scratch.begin()), std::make_move_iterator(scratch.end())
				);
				scratch = std::move(fitted);
			}
			peak = 0;
		}

	  private:
		// The most used of each array this period, in the order they are offered.
		std::vector<size_t> Peaks;
		size_t Next = 0;
		uint64_t PeriodStart = 0;
		bool Closing = false;
	};
}
