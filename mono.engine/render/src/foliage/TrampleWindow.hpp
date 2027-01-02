#pragma once

// The trodden ground round one eye, as `foliage-trample.glsl` reads it.
//
// A window of 256 metres is divided into cells of a quarter of a metre, by their number from
// the world's own zero, so it wraps round as the eye goes and the world's origin may move under
// it. On a round world they lie in the plane of the ground near the eye. Only tiles that somebody went
// through have cells. Each cell keeps the last press and the one before it with their times, and the shader
// works out how far each has risen, so a trail that stands or rises sends nothing.
//
// **Pressed on the CPU.** One strip of a character's way is about a hundred cells and 2.4
// microseconds, measured on a desktop core that was busy with other work too, and what is sent is
// the pages it lies in, 4 KiB each. A compute pass would need the same strips sent and a
// dispatch between two barriers, which alone cost more than that.

#include <engine/scene/foliage/Trample.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::render {
	// Of `foliage-trample.glsl`.
	//@{
	inline constexpr double TRAMPLE_CELL = 0.25;
	// Cells along a tile, and tiles along the window.
	inline constexpr int64_t TRAMPLE_TILE = 16, TRAMPLE_TILES = 64;
	// Metres after which heights are the same again, and ticks of a cell's clock in a second.
	inline constexpr double TRAMPLE_HEIGHTS = 1024.0, TRAMPLE_CLOCK = 128.0;
	//@}
	// Pages the window holds at most, 8 MiB of them.
	inline constexpr uint32_t MAXIMUM_TRAMPLE_PAGES = 2048;
	// Strips one frame reads again at most for tiles that came into the window. A whole row of
	// them has fewer, and an eye that jumped to well trodden ground has it whole in some frames.
	inline constexpr uint32_t MAXIMUM_TRAMPLE_REPLAY = 1024;

	class TrampleWindow {
	  public:
		// One press: which way, how flat and how high, then when and how worn.
		struct Press {
			uint32_t Push = 0, When = 0;
			bool operator==(const Press &) const = default;
		};
		// The last one and the one before.
		struct Cell {
			Press Now, Before;
		};
		static_assert(sizeof(Cell) == 16);
		static constexpr size_t PAGE_CELLS = size_t(TRAMPLE_TILE * TRAMPLE_TILE);
		static constexpr uint32_t PAGE_BYTES = uint32_t(PAGE_CELLS * sizeof(Cell));
		// Pages of the table that says where each tile's cells are.
		static constexpr uint32_t TABLE_PAGES =
			uint32_t(TRAMPLE_TILES * TRAMPLE_TILES * sizeof(uint32_t)) / PAGE_BYTES;

		// Brings the window up to date with a trail.
		//
		// @param x     Where the eye is, in metres from the world's zero as `chart` has them, and so
		//              is `z`.
		// @param chart The frame the cells lie in. All is read again when it changes.
		void
		Follow(const scene::TrampleTrail &trail, double x, double z, const scene::TrampleChart &chart = {});

		// Whether any tile has cells.
		bool Live() const {
			return Pages > Free.size();
		}
		// Whether tiles that came into the window are still read.
		bool Filling() const {
			return Fills;
		}
		// Everything, the table first.
		std::span<const std::byte> Bytes() const {
			return std::as_bytes(std::span(Cells));
		}
		// The pages that changed since they were last taken, in order. All of them after `Forget`.
		std::vector<uint32_t> TakeChanged();
		// The device has none of it.
		void Forget();

		// The cell over a place in metres from the world's zero, as the chart has them, or null
		// where none was pressed.
		const Cell *Find(double x, double z) const;

		// The clock of the cells at a time.
		static uint32_t ClockOf(double seconds);

	  private:
		struct Tile {
			int64_t X = INT64_MIN, Z = INT64_MIN;
			// 0 is none.
			uint32_t Page = 0;
			// When its cells were last pressed.
			double Pressed = 0.0;
			// Whether what was pressed there is still read, from the oldest on.
			bool Fresh = false;
		};

		void Clear();
		void Drop(Tile &tile);
		Tile &TileOf(int64_t x, int64_t z) {
			return Tiles[size_t((z & (TRAMPLE_TILES - 1)) * TRAMPLE_TILES + (x & (TRAMPLE_TILES - 1)))];
		}
		// Presses one stamp, into the fresh tiles or into the others.
		//
		// @return Whether it lay in any.
		bool PressStamp(const scene::TrampleStamp &stamp, bool fresh);
		void PressCell(Cell &cell, const scene::TramplePress &press, double height, double seconds);
		void Mark(uint32_t page) {
			if (page >= Changed.size()) Changed.resize(page + 1, false);
			Changed[page] = true;
		}

		std::array<Tile, size_t(TRAMPLE_TILES *TRAMPLE_TILES)> Tiles;
		scene::TrampleChart Chart;
		std::vector<Cell> Cells;
		std::vector<uint32_t> Free;
		std::vector<bool> Changed;
		// Pages made so far, without those of the table.
		uint32_t Pages = 0;
		// What was read of the trail.
		uint64_t World = 0, Read = 0;
		// The next to read for the fresh tiles.
		uint64_t Fill = 0;
		bool Fills = false;
		double Seconds = 0.0, Swept = 0.0;
		float Longest = 0.0f;
		// The tile of the window's low corner.
		int64_t LowX = INT64_MIN, LowZ = INT64_MIN;
	};
}
