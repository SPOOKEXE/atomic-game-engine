#pragma once

// A queue for whatever spreads from the lowest place upwards.
//
// @tier L7 · shared

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace engine::scene::detail {
	// Gives numbers back smallest first, for as long as none is put in that is smaller
	// than the last one given back. Each is filed under the highest bit it differs from
	// that one in, so it moves a few times at most, where a heap would sift it through
	// memory all over.
	class RisingQueue {
	  public:
		bool Empty() const {
			return Held == 0;
		}
		void Push(uint64_t value) {
			Bins[size_t(std::bit_width(value ^ Last))].push_back(value);
			++Held;
		}
		uint64_t Pop() {
			if (Bins[0].empty()) {
				size_t at = 1;
				while (Bins[at].empty())
					++at;
				Moved.swap(Bins[at]);
				Last = *std::ranges::min_element(Moved);
				for (const uint64_t value : Moved)
					Bins[size_t(std::bit_width(value ^ Last))].push_back(value);
				Moved.clear();
			}
			const uint64_t value = Bins[0].back();
			Bins[0].pop_back();
			--Held;
			return value;
		}

	  private:
		std::array<std::vector<uint64_t>, 65> Bins;
		std::vector<uint64_t> Moved;
		uint64_t Last = 0;
		size_t Held = 0;
	};
}
