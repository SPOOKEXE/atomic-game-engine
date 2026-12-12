#include "portal/CaptureAtlas.hpp"

#include <algorithm>
#include <bit>

namespace engine::render {

	bool CaptureCells::Test(uint32_t page, uint32_t level, uint32_t index) const {
		return (Levels[page][level][index >> 6] >> (index & 63u) & 1u) != 0;
	}

	void CaptureCells::Set(uint32_t page, uint32_t level, uint32_t index, bool free) {
		uint64_t &word = Levels[page][level][index >> 6];
		const uint64_t bit = uint64_t{1} << (index & 63u);
		word = free ? word | bit : word & ~bit;
	}

	std::optional<uint32_t> CaptureCells::FindFree(uint32_t page, uint32_t level) const {
		const auto &words = Levels[page][level];
		for (size_t at = 0; at < words.size(); ++at) {
			if (words[at] != 0) {
				return static_cast<uint32_t>(at * 64 + size_t(std::countr_zero(words[at])));
			}
		}
		return std::nullopt;
	}

	std::optional<CaptureCells::Cell>
	CaptureCells::Allocate(uint32_t width, uint32_t height, uint32_t maxPages) {
		const uint32_t side = std::bit_ceil(std::max({width, height, CAPTURE_ATLAS_MIN_CELL}));
		if (side > CAPTURE_ATLAS_PAGE) {
			return std::nullopt;
		}
		const auto want = static_cast<uint32_t>(std::countr_zero(CAPTURE_ATLAS_PAGE / side));
		for (uint32_t page = 0;; ++page) {
			if (page == Levels.size()) {
				if (page >= maxPages) {
					return std::nullopt;
				}
				// A new page is one free cell at level 0.
				auto &levels = Levels.emplace_back(LEVELS);
				for (uint32_t level = 0; level < LEVELS; ++level) {
					const size_t cells = size_t{1} << (2 * level);
					levels[level].assign((cells + 63) / 64, 0);
				}
				Set(page, 0, 0, true);
			}
			// The smallest free cell that holds `side`, split down to it.
			for (uint32_t level = want + 1; level-- > 0;) {
				const auto found = FindFree(page, level);
				if (!found) {
					continue;
				}
				uint32_t index = *found;
				Set(page, level, index, false);
				for (; level < want; ++level) {
					const uint32_t across = 1u << level;
					const uint32_t x = (index % across) * 2;
					const uint32_t y = (index / across) * 2;
					const uint32_t below = across * 2;
					Set(page, level + 1, y * below + x + 1, true);
					Set(page, level + 1, (y + 1) * below + x, true);
					Set(page, level + 1, (y + 1) * below + x + 1, true);
					index = y * below + x;
				}
				const uint32_t across = 1u << want;
				return Cell{page, want, (index % across) * side, (index / across) * side};
			}
		}
	}

	void CaptureCells::Free(const Cell &cell) {
		uint32_t level = cell.Level;
		const uint32_t side = SideOf(level);
		uint32_t x = cell.X / side;
		uint32_t y = cell.Y / side;
		while (true) {
			const uint32_t across = 1u << level;
			Set(cell.Page, level, y * across + x, true);
			if (level == 0) {
				return;
			}
			const uint32_t left = x & ~1u;
			const uint32_t top = y & ~1u;
			const uint32_t siblings[4] = {
				top * across + left,
				top * across + left + 1,
				(top + 1) * across + left,
				(top + 1) * across + left + 1,
			};
			for (const uint32_t sibling : siblings) {
				if (!Test(cell.Page, level, sibling)) {
					return;
				}
			}
			for (const uint32_t sibling : siblings) {
				Set(cell.Page, level, sibling, false);
			}
			x = left / 2;
			y = top / 2;
			--level;
		}
	}
}
