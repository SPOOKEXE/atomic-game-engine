#pragma once

// Where small mirror captures live inside shared atlas pages, without a device.
//
// A frame of a mirror ball renders hundreds of captures a few dozen pixels
// across. Each one in its own texture costs a render pass and, where a pane
// samples it, a descriptor set of its own. Packed into a few large pages they
// render as viewport regions inside one pass per page, and the panes that
// sample them bind one texture.
//
// Two placements, for two lifetimes:
//
// - `CaptureCells` places a root capture, which a surface slot keeps across
//   frames until its size changes. Square power-of-two cells, split and joined
//   as buddies, so a freed cell is whole again for the next size asked.
// - `PackCaptureShelves` places one frame's deeper captures, which are written
//   and sampled within the frame. Shelves over pages reused every frame.
//
// A region is sampled through its own rectangle and never past it (the shader
// clamps to half a texel inside), so regions need no padding between them.

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace engine::render {

	// The side of every atlas page, in texels.
	inline constexpr uint32_t CAPTURE_ATLAS_PAGE = 2048;

	// The smallest cell `CaptureCells` hands out.
	inline constexpr uint32_t CAPTURE_ATLAS_MIN_CELL = 16;

	// The largest root capture side kept in an atlas; a larger one keeps its
	// own textures, where an atlas cell would waste most of a page.
	inline constexpr uint32_t CAPTURE_ATLAS_MAX_ROOT = 512;

	// How many root pages one bank may hold before slots keep their own
	// textures instead.
	inline constexpr uint32_t CAPTURE_ATLAS_MAX_ROOT_PAGES = 16;

	// One placed rectangle: page index and top-left texel.
	struct CaptureRegion {
		uint32_t Page = 0;
		uint32_t X = 0;
		uint32_t Y = 0;
	};

	// Square buddy cells over any number of `CAPTURE_ATLAS_PAGE` pages.
	class CaptureCells {
	  public:
		// A cell, which `Free` takes back. `Level` 0 is a whole page.
		struct Cell {
			uint32_t Page = 0;
			uint32_t Level = 0;
			uint32_t X = 0;
			uint32_t Y = 0;
		};

		// A cell whose side is at least `width` and `height`, from the first
		// page with room. Adds a page when none has room and fewer than
		// `maxPages` exist. Empty for a size larger than a page.
		std::optional<Cell> Allocate(uint32_t width, uint32_t height, uint32_t maxPages);

		// Returns a cell from `Allocate`, joining it with its free buddies.
		void Free(const Cell &cell);

		uint32_t Pages() const {
			return static_cast<uint32_t>(Levels.size());
		}

		// The side of a cell at `level`.
		static uint32_t SideOf(uint32_t level) {
			return CAPTURE_ATLAS_PAGE >> level;
		}

	  private:
		static constexpr uint32_t LEVELS = 8; // 2048 down to 16

		// Per page, per level, one bit per cell (row major): set when free.
		std::vector<std::vector<std::vector<uint64_t>>> Levels;

		bool Test(uint32_t page, uint32_t level, uint32_t index) const;
		void Set(uint32_t page, uint32_t level, uint32_t index, bool free);
		std::optional<uint32_t> FindFree(uint32_t page, uint32_t level) const;
	};

	// Packs `sizes` (width, height) into shelves over pages of
	// `CAPTURE_ATLAS_PAGE`, starting a new page when one fills. Writes one
	// region per size to `placed` and returns how many pages were used, or
	// empty when a size does not fit in a page.
	std::optional<uint32_t> PackCaptureShelves(
		std::span<const std::pair<uint32_t, uint32_t>> sizes, std::vector<CaptureRegion> &placed
	);
}
