// See `TrampleWindow.hpp`.

#include "TrampleWindow.hpp"

#include <engine/core/Profiling.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace engine::render {
	namespace {
		// Another press within this many seconds is the same step.
		constexpr double SAME_STEP = 0.5;
		// Seconds after which who comes by comes by again, and how much more worn that makes a way.
		constexpr double AGAIN = 2.0;
		constexpr float WORN_STEP = 0.25f;
		// Metres between two floors.
		constexpr double FLOOR = 1.5;
		// Seconds between two looks for tiles that have risen.
		constexpr double SWEEP = 1.0;

		int64_t CellOf(double metres) {
			return int64_t(std::floor(metres / TRAMPLE_CELL));
		}
		int64_t TileAt(double metres) {
			return int64_t(std::floor(metres / (TRAMPLE_CELL * double(TRAMPLE_TILE))));
		}
		uint32_t Signed(float value) {
			return uint32_t(
					   int32_t(std::clamp(value, -1.0f, 1.0f) * 127.0f + (value < 0.0f ? -0.5f : 0.5f))
				   ) &
				   0xFFu;
		}
		uint32_t Share(float value, float most) {
			return uint32_t(std::clamp(value, 0.0f, 1.0f) * most + 0.5f);
		}
		float SignedOf(uint32_t bits) {
			return std::max(float(int8_t(bits & 0xFFu)) / 127.0f, -1.0f);
		}

		// What a cell keeps of a press.
		struct Kept {
			float Strength = 0.0f, Worn = 0.0f;
			// Metres, wrapped.
			double Height = 0.0;
			// Seconds since, within half a turn of the clock.
			double Age = 0.0;
			bool Empty = true;
		};
		Kept KeptOf(const TrampleWindow::Press &press, uint32_t now) {
			Kept kept;
			kept.Empty = press.Push == 0 && press.When == 0;
			const float x = SignedOf(press.Push), z = SignedOf(press.Push >> 8);
			kept.Strength = std::max(std::sqrt(x * x + z * z), float(press.Push >> 16 & 0xFFu) / 255.0f);
			kept.Worn = float(press.When >> 4 & 15u) / 15.0f;
			kept.Height = double((press.When & 15u) << 8 | press.Push >> 24) * TRAMPLE_CELL;
			kept.Age = double(int32_t((now - (press.When >> 8)) << 8) >> 8) / TRAMPLE_CLOCK;
			return kept;
		}
		bool SameFloor(double a, double b) {
			const double apart = std::abs(a - b);
			return std::min(apart, TRAMPLE_HEIGHTS - apart) < FLOOR;
		}
	}

	uint32_t TrampleWindow::ClockOf(double seconds) {
		return uint32_t(uint64_t(std::max(seconds, 0.0) * TRAMPLE_CLOCK)) & 0xFFFFFFu;
	}

	const TrampleWindow::Cell *TrampleWindow::Find(double x, double z) const {
		const int64_t tileX = TileAt(x), tileZ = TileAt(z);
		const Tile &tile = const_cast<TrampleWindow *>(this)->TileOf(tileX, tileZ);
		if (tile.Page == 0 || tile.X != tileX || tile.Z != tileZ) return nullptr;
		return &Cells
			[tile.Page * PAGE_CELLS +
			 size_t((CellOf(z) & (TRAMPLE_TILE - 1)) * TRAMPLE_TILE + (CellOf(x) & (TRAMPLE_TILE - 1)))];
	}

	void TrampleWindow::Clear() {
		Tiles.fill({});
		Free.clear();
		Pages = 0;
		Read = 0;
		Fills = false;
		LowX = LowZ = INT64_MIN;
		Cells.assign(Cells.empty() ? 0 : TABLE_PAGES * PAGE_CELLS, {});
		Forget();
	}

	void TrampleWindow::Forget() {
		Changed.assign(Cells.size() / PAGE_CELLS, true);
	}

	std::vector<uint32_t> TrampleWindow::TakeChanged() {
		std::vector<uint32_t> pages;
		for (uint32_t page = 0; page < Changed.size(); ++page)
			if (Changed[page]) pages.push_back(page);
		Changed.assign(Changed.size(), false);
		return pages;
	}

	void TrampleWindow::Drop(Tile &tile) {
		if (tile.Page == 0) return;
		Free.push_back(std::exchange(tile.Page, 0));
		const size_t row = size_t(&tile - Tiles.data());
		reinterpret_cast<uint32_t *>(Cells.data())[row] = 0;
		Mark(uint32_t(row * sizeof(uint32_t) / PAGE_BYTES));
	}

	void
	TrampleWindow::PressCell(Cell &cell, const scene::TramplePress &press, double height, double seconds) {
		const uint32_t now = ClockOf(seconds);
		const double wrapped = height - TRAMPLE_HEIGHTS * std::floor(height / TRAMPLE_HEIGHTS);
		const Kept last = KeptOf(cell.Now, now), before = KeptOf(cell.Before, now);
		const auto stands = [&](const Kept &kept) {
			if (kept.Empty || !SameFloor(kept.Height, wrapped)) return 0.0f;
			return kept.Strength * scene::TrampleLeft(float(std::max(kept.Age, 0.0)), Longest, kept.Worn);
		};
		const float left = stands(last);
		// The strip before pressed what lies behind this one.
		if (press.Behind && press.Strength <= std::max(left, stands(before))) return;
		const bool same = !last.Empty && SameFloor(last.Height, wrapped);
		float worn = left > 0.0f ? last.Worn : 0.0f;
		TrampleWindow::Press made;
		const uint32_t level = uint32_t(wrapped / TRAMPLE_CELL) & 0xFFFu;
		made.Push = Signed(press.PushX) | Signed(press.PushZ) << 8 | Share(press.Crush, 255.0f) << 16 |
					(level & 0xFFu) << 24;
		if (same && last.Age < SAME_STEP) {
			// Still arriving, so it takes the time of what it replaces.
			if (press.Strength <= last.Strength) return;
			made.When = (cell.Now.When & ~15u) | level >> 8;
			cell.Now = made;
			return;
		}
		if (left > 0.0f && last.Age >= AGAIN && !press.Behind) worn = std::min(worn + WORN_STEP, 1.0f);
		made.When = now << 8 | Share(worn, 15.0f) << 4 | level >> 8;
		cell.Before = cell.Now;
		cell.Now = made;
	}

	bool TrampleWindow::PressStamp(const scene::TrampleStamp &stamp, bool fresh) {
		const double reach = double(stamp.Side) + double(scene::TRAMPLE_BRUSH);
		const auto range = [&](double from, float way, float axis) {
			const double low = from + std::min(double(way), 0.0) - std::abs(double(axis)) - reach,
						 high = from + std::max(double(way), 0.0) + std::abs(double(axis)) + reach;
			return std::pair(low, high);
		};
		const auto [lowX, highX] = range(stamp.From[0], stamp.Way.X, stamp.Axis.X);
		const auto [lowZ, highZ] = range(stamp.From[2], stamp.Way.Z, stamp.Axis.Z);
		bool any = false;
		for (int64_t tileZ = std::max(TileAt(lowZ), LowZ);
			 tileZ <= std::min(TileAt(highZ), LowZ + TRAMPLE_TILES - 1);
			 ++tileZ)
			for (int64_t tileX = std::max(TileAt(lowX), LowX);
				 tileX <= std::min(TileAt(highX), LowX + TRAMPLE_TILES - 1);
				 ++tileX) {
				Tile &tile = TileOf(tileX, tileZ);
				if (fresh != tile.Fresh) continue;
				any = true;
				const int64_t fromX = std::max(CellOf(lowX), tileX * TRAMPLE_TILE),
							  toX = std::min(CellOf(highX), (tileX + 1) * TRAMPLE_TILE - 1);
				const int64_t fromZ = std::max(CellOf(lowZ), tileZ * TRAMPLE_TILE),
							  toZ = std::min(CellOf(highZ), (tileZ + 1) * TRAMPLE_TILE - 1);
				bool pressed = false;
				for (int64_t z = fromZ; z <= toZ; ++z)
					for (int64_t x = fromX; x <= toX; ++x) {
						const scene::TramplePress press = scene::TramplePressOf(
							stamp,
							float((double(x) + 0.5) * TRAMPLE_CELL - stamp.From[0]),
							float((double(z) + 0.5) * TRAMPLE_CELL - stamp.From[2])
						);
						if (press.Strength < 0.02f) continue;
						if (tile.Page == 0) {
							if (Free.empty() && Pages == MAXIMUM_TRAMPLE_PAGES) return any;
							if (Free.empty()) {
								Cells.resize((TABLE_PAGES + ++Pages) * PAGE_CELLS);
								tile.Page = TABLE_PAGES + Pages - 1;
							} else {
								tile.Page = Free.back();
								Free.pop_back();
								std::fill_n(
									Cells.begin() + ptrdiff_t(tile.Page * PAGE_CELLS), PAGE_CELLS, Cell{}
								);
							}
							const size_t row = size_t(&tile - Tiles.data());
							reinterpret_cast<uint32_t *>(Cells.data())[row] = tile.Page;
							Mark(uint32_t(row * sizeof(uint32_t) / PAGE_BYTES));
						}
						Cell &cell = Cells
							[tile.Page * PAGE_CELLS +
							 size_t((z & (TRAMPLE_TILE - 1)) * TRAMPLE_TILE + (x & (TRAMPLE_TILE - 1)))];
						PressCell(cell, press, stamp.From[1] + double(press.Rise), stamp.Seconds);
						pressed = true;
					}
				if (!pressed) continue;
				tile.Pressed = std::max(tile.Pressed, stamp.Seconds);
				Mark(tile.Page);
			}
		return any;
	}

	void TrampleWindow::Follow(
		const scene::TrampleTrail &trail, double x, double z, const scene::TrampleChart &chart
	) {
		// Another world, one set back to an earlier moment, one that remembers nothing, or cells that
		// lie another way.
		if (chart != Chart || trail.World != World || trail.Seconds < Seconds || trail.Next < Read ||
			trail.Longest <= 0.0f) {
			if (Live() || Read != 0) Clear();
			World = trail.World;
			Chart = chart;
			Read = 0;
		}
		Seconds = trail.Seconds;
		Longest = trail.Longest;
		if (trail.First == trail.Next && !Live()) {
			Read = trail.Next;
			Fills = false;
			LowX = LowZ = INT64_MIN;
			return;
		}
		ENGINE_PROFILE_CAT("trampled ground", core::ProfileCategory::Render);
		if (Cells.empty()) {
			Cells.resize(TABLE_PAGES * PAGE_CELLS);
			Forget();
		}

		// What was pressed more than its longest time ago stands again.
		if (Seconds - Swept >= SWEEP || Seconds < Swept) {
			Swept = Seconds;
			for (Tile &tile : Tiles)
				if (tile.Page != 0 && Seconds - tile.Pressed > double(scene::TRAMPLE_WORN * Longest))
					Drop(tile);
		}

		// The tiles that came in read again what was pressed there, in the order it was.
		const int64_t lowX = TileAt(x) - TRAMPLE_TILES / 2, lowZ = TileAt(z) - TRAMPLE_TILES / 2;
		if (lowX != LowX || lowZ != LowZ) {
			LowX = lowX;
			LowZ = lowZ;
			for (int64_t tileZ = lowZ; tileZ < lowZ + TRAMPLE_TILES; ++tileZ)
				for (int64_t tileX = lowX; tileX < lowX + TRAMPLE_TILES; ++tileX) {
					Tile &tile = TileOf(tileX, tileZ);
					// One that is not read to its end begins again.
					tile.Fresh = tile.Fresh || tile.X != tileX || tile.Z != tileZ;
					if (!tile.Fresh) continue;
					Drop(tile);
					tile.X = tileX;
					tile.Z = tileZ;
					tile.Pressed = 0.0;
				}
			Fill = trail.First;
			Fills = true;
		}
		for (uint64_t number = std::max(Read, trail.First); number < trail.Next; ++number)
			(void)PressStamp(Chart.Into(trail.At(number)), false);
		Read = trail.Next;
		if (!Fills) return;
		Fill = std::max(Fill, trail.First);
		for (uint32_t read = 0; Fill < trail.Next && read < MAXIMUM_TRAMPLE_REPLAY; ++Fill)
			read += PressStamp(Chart.Into(trail.At(Fill)), true) ? 1 : 0;
		if (Fill < trail.Next) return;
		Fills = false;
		for (Tile &tile : Tiles)
			tile.Fresh = false;
	}
}
