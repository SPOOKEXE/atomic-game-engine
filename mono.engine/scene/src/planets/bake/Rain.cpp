// See `Rain.hpp`.
//
// Each cell comes to rest between what the plates gave it and the cell its water runs to:
// the more water, the nearer to the lower one. So a crest that drains nothing keeps its
// height, a stream falls steeply near its spring and hardly at all near the sea, and a chain
// of mountains stays as high as it was with valleys cut deep into it.
//
// The law is that of streams that lose height as the root of the water they carry (Whipple
// and Tucker, 1999), solved from the sea up in one pass as Braun and Willett (2013) do.
// `IsleMap.cpp` does the same for land that has no height given.

#include "Rain.hpp"

#include "../../terrain/RisingQueue.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

namespace engine::scene::bake {
	namespace {
		// Rises as the level does, to the bit: a small body has hills of centimetres.
		uint64_t KeyOf(float level, uint32_t cell) {
			const auto bits = std::bit_cast<uint32_t>(level + 0.0f);
			return uint64_t(bits ^ (bits >> 31 != 0 ? 0xffff'ffffu : 0x8000'0000u)) << 32 | cell;
		}
	}

	bool Drainage::Flood(
		const std::vector<float> &height,
		const std::vector<uint8_t> &ends,
		double rise,
		uint64_t seed,
		const Watch &watch
	) {
		const auto count = uint32_t(Cells.Count);
		Order.clear();
		Order.reserve(count);
		Down.assign(count, NOWHERE);
		constexpr float DRY = 1.0e9f;
		Level.assign(count, DRY);
		detail::RisingQueue open;
		// The way back from a cell beside, but over an edge.
		constexpr std::array<uint8_t, 8> BACK{1, 0, 3, 2, 7, 6, 5, 4};
		const auto spread = [&](uint32_t cell) {
			const bool edge = Cells.AtEdge(cell);
			for (uint32_t way = 0; way < 8; ++way) {
				const uint32_t beside = Cells.Beside(cell, way);
				if (beside == PlanetMap::NO_CELL || Level[beside] != DRY) continue;
				double over = 0.0;
				// By uneven steps, or water over a wide hollow would run dead straight.
				if (rise > 0.0) over = rise * (1.5 + Part(Hash(seed, beside, cell), 0));
				Level[beside] = std::max(height[beside], float(double(Level[cell]) + over));
				uint8_t back = BACK[way];
				if (edge && Cells.Beside(beside, back) != cell)
					for (back = 0; back < 8 && Cells.Beside(beside, back) != cell;)
						++back;
				Down[beside] = back;
				open.Push(KeyOf(Level[beside], beside));
			}
		};
		bool any = false;
		for (uint32_t cell = 0; cell < count; ++cell)
			if (ends[cell] != 0) Level[cell] = height[cell], any = true;
		for (uint32_t cell = 0; cell < count; ++cell)
			if (ends[cell] != 0) {
				// The sea is level, whatever its floor is.
				bool shore = false;
				for (uint32_t way = 0; way < 8 && !shore; ++way) {
					const uint32_t beside = Cells.Beside(cell, way);
					shore = beside != PlanetMap::NO_CELL && ends[beside] == 0;
				}
				if (shore) open.Push(KeyOf(Level[cell], cell));
			}
		if (!any) return !watch.Stopped();
		// A large map takes seconds here, so it looks at the stop now and then.
		for (uint32_t taken = 0; !open.Empty(); ++taken) {
			if (taken % 65'536 == 0 && watch.Stopped()) return false;
			const auto cell = uint32_t(open.Pop());
			if (ends[cell] == 0) Order.push_back(cell);
			spread(cell);
		}
		return !watch.Stopped();
	}

	void Drainage::Steepen(uint64_t seed) {
		// By what each cell reads of its neighbours' levels, which stay as they are.
		Each(Order.size(), 4'096, [&](size_t index) {
			const uint32_t cell = Order[index];
			double most = 0.0;
			for (uint32_t way = 0; way < 8; ++way) {
				const uint32_t beside = Cells.Beside(cell, way);
				if (beside == PlanetMap::NO_CELL || !(Level[beside] < Level[cell])) continue;
				// No cell likes its eight ways alike, or valleys would lie along them.
				const double likes = 1.0 + 0.35 * Part(Hash(seed, cell, int64_t(way)), 20);
				const double steep =
					(double(Level[cell]) - double(Level[beside])) / Cells.Far(cell, way) * likes;
				if (steep > most) most = steep, Down[cell] = uint8_t(way);
			}
		});
	}

	void Drainage::Uncross() {
		// A place in `Order` for each cell of land and none for an end, which lies lower than all.
		std::vector<uint32_t> rank(Cells.Count, 0);
		for (size_t index = 0; index < Order.size(); ++index)
			rank[Order[index]] = uint32_t(index) + 1;
		const auto slants = [&](uint32_t cell) { return Down[cell] >= 4 && Down[cell] < NOWHERE; };
		// The way over an edge from one cell to another, or `NOWHERE`.
		const auto across = [&](uint32_t from, uint32_t to) {
			for (uint8_t way = 0; way < 4; ++way)
				if (Cells.Beside(from, way) == to) return way;
			return NOWHERE;
		};
		for (const uint32_t cell : Order) {
			if (!slants(cell)) continue;
			const uint32_t to = Cells.Beside(cell, Down[cell]);
			for (uint32_t way = 0; way < 4; ++way) {
				const uint32_t other = Cells.Beside(cell, way);
				if (!slants(other)) continue;
				const uint32_t end = Cells.Beside(other, Down[other]);
				const uint8_t mine = across(cell, end), its = across(other, to);
				if (mine == NOWHERE || its == NOWHERE || across(end, to) == NOWHERE) continue;
				// Each end lies lower than what runs to it, so the lower lies below both.
				if (rank[end] < rank[to])
					Down[cell] = mine;
				else
					Down[other] = its;
				break;
			}
		}
	}

	void Drainage::Gather(const std::vector<float> &runs) {
		Water.assign(Cells.Count, 0.0f);
		for (auto at = Order.rbegin(); at != Order.rend(); ++at) {
			const uint32_t cell = *at;
			Water[cell] += float(double(runs[cell]) * Cells.AreaOf(cell));
			if (Down[cell] != NOWHERE) Water[Cells.Beside(cell, Down[cell])] += Water[cell];
		}
	}

	void WearDown(
		Land &land,
		const Grid &grid,
		double kilometres,
		uint64_t seed,
		int rounds,
		const Watch &watch,
		double from,
		double to
	) {
		const size_t count = grid.Count;
		std::vector<uint8_t> ends(count);
		std::vector<float> level(count);
		Each(count, 4'096, [&](size_t cell) {
			ends[cell] = land.IsSea(cell) ? 1 : 0;
			if (land.IsSea(cell)) land.Height[cell] = 0.0f;
		});
		// A slope that goes on over a wide cell is gentler than one over a narrow one.
		const double cell = 0.5 * std::numbers::pi / grid.Side * kilometres;
		const double stands = 0.62 * std::pow(std::max(cell, 0.02) / 0.5, -0.3);
		// Dry land has its storms too.
		std::vector<float> wear(count);
		Each(count, 4'096, [&](size_t at) { wear[at] = float(0.12 + std::min(double(land.Runs[at]), 2.0)); });
		Drainage drainage(grid);
		for (int round = 0; round < rounds; ++round) {
			if (!watch.Tell(PlanetBakeStep::Rain, from + (to - from) * round / rounds)) return;
			if (!drainage.Flood(land.Height, ends, 0.02, seed + uint64_t(round), watch)) return;
			drainage.Steepen(seed + 77);
			if (watch.Stopped()) return;
			drainage.Gather(wear);
			if (watch.Stopped()) return;
			for (const uint32_t at : drainage.Order) {
				const uint32_t down = grid.Beside(at, drainage.Down[at]);
				const double way = grid.Far(at, drainage.Down[at]);
				const double below = std::max(double(land.Height[down]), 0.0);
				const double given = double(land.Given[at]);
				if (given <= below) {
					// A hollow fills up to what lets its water out.
					land.Height[at] = float(below + 0.02);
					continue;
				}
				const double soft = 1.7 - 1.2 * double(land.Rock[at]);
				const double carried = 5.0 * soft * std::sqrt(double(drainage.Water[at])) / way;
				const double rest = (given + carried * below) / (1.0 + carried);
				const double steepest = stands * double(land.Steep[at]) *
										(0.6 + 0.8 * double(land.Rock[at])) * way * kilometres * 1'000.0;
				land.Height[at] = float(below + std::clamp(rest - below, 0.02, steepest));
			}
			if (watch.Stopped()) return;
			// Soil creeps down and rounds what is sharp.
			Each(count, 4'096, [&](size_t at) {
				if (ends[at] != 0) {
					level[at] = 0.0f;
					return;
				}
				double sum = 0.0, total = 0.0;
				for (uint32_t to = 0; to < 8; ++to)
					if (const uint32_t beside = grid.Beside(uint32_t(at), to); beside != PlanetMap::NO_CELL) {
						const double weight = to < 4 ? 2.0 : 1.0;
						sum += weight * double(land.Height[beside]), total += weight;
					}
				const double round = 0.06 + 0.22 * (1.0 - double(land.Steep[at]));
				level[at] = float(Mix(double(land.Height[at]), sum / total, round));
			});
			land.Height.swap(level);
		}
	}
}
