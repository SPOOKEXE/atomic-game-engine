// See `GroundBounds.hpp`. One of the files `CMakeLists.txt` compiles without fusing products.

#include "GroundBounds.hpp"

#include <engine/scene/planets/PlanetMap.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace engine::scene::detail {
	namespace {
		// More points than this over one brick are a body too small for its voxels, and then the
		// heights it lies between have to do.
		constexpr int32_t WIDEST = 96;

		// Metres from point to point. The narrowest hills and the foot of a cliff are over a metre
		// wide, so finer than that only follows the voxels.
		double Apart(double voxel) {
			return voxel <= 1.0 ? voxel : std::max(1.0, voxel * 0.5);
		}

		int32_t TileOf(int32_t point) {
			return point >> 3;
		}
		static_assert(GrownHeights::SIDE == 8);
	}

	GroundBounds::GroundBounds(
		const RoundGround &ground, float voxelSize, const TerrainBrickKey &key, int32_t beside
	)
		: Ground(ground), Voxel(voxelSize), Beside(beside) {
		const std::array<int32_t, 3> brick{key.X, key.Y, key.Z};
		for (size_t axis = 0; axis < 3; ++axis)
			Low[axis] = double(brick[axis]) * TERRAIN_BRICK * Voxel;
		constexpr double MIDDLE = (TERRAIN_BRICK - 1) * 0.5;
		const PlanetPlace middle = PlaceOf(MIDDLE, MIDDLE, MIDDLE);
		const double around = (MIDDLE + beside) * 1.7320509 * Voxel;
		const std::array<int32_t, 3> from{-beside, -beside, -beside};
		const std::array<int32_t, 3> to{
			TERRAIN_BRICK - 1 + beside, TERRAIN_BRICK - 1 + beside, TERRAIN_BRICK - 1 + beside
		};
		const std::span<const RoundGround::Body> bodies = ground.Bodies();
		for (size_t index = 0; index < bodies.size(); ++index) {
			const RoundGround::Body &body = bodies[index];
			PlanetPlace way{};
			double square = 0.0;
			for (size_t axis = 0; axis < 3; ++axis) {
				way[axis] = middle[axis] - body.Middle[axis];
				square += way[axis] * way[axis];
			}
			const double length = std::sqrt(square);
			if (length - around > body.Outer || length + around < body.Inner) continue;
			Sheet sheet;
			sheet.Body = index;
			for (size_t axis = 0; axis < 3; ++axis)
				if (std::abs(way[axis]) > std::abs(way[sheet.Axis])) sheet.Axis = axis;
			sheet.Sign = way[sheet.Axis] < 0.0 ? -1.0 : 1.0;
			const double apart = Apart(Voxel);
			sheet.Steps = body.Radius / apart;
			// Between points this far from each other a cliff at a shore may stand unseen.
			const PlanetMap *const map = body.Land->Map();
			constexpr double CLIFF = 28.0;
			sheet.Margin =
				Voxel * 0.25 + (apart > 2.0 && map != nullptr && map->About().HasSea ? CLIFF : 0.0);
			std::array<int32_t, 2> last{};
			if (!Shadow(sheet, from, to, sheet.First, last)) continue;
			for (size_t side = 0; side < 2; ++side) {
				sheet.Count[side] = last[side] - sheet.First[side] + 1;
				sheet.TileFirst[side] = TileOf(sheet.First[side]);
				sheet.TileCount[side] = TileOf(last[side]) - sheet.TileFirst[side] + 1;
			}
			if (std::max(sheet.Count[0], sheet.Count[1]) > WIDEST) continue;
			sheet.Tile = Tiles.size();
			for (int32_t row = 0; row < sheet.TileCount[1]; ++row)
				for (int32_t column = 0; column < sheet.TileCount[0]; ++column)
					Tiles.push_back(GrownHeightsOf(
						ground.Signature(),
						voxelSize,
						{body.Land,
						 sheet.Axis,
						 sheet.Sign,
						 sheet.Steps,
						 {sheet.TileFirst[0] + column, sheet.TileFirst[1] + row}},
						index
					));
			Sheets.push_back(std::move(sheet));
		}
	}

	bool GroundBounds::Shadow(
		const Sheet &sheet,
		const std::array<int32_t, 3> &from,
		const std::array<int32_t, 3> &to,
		std::array<int32_t, 2> &first,
		std::array<int32_t, 2> &last
	) const {
		const PlanetPlace &middle = Ground.Bodies()[sheet.Body].Middle;
		// Lines stay lines on it, so the shadow of a box is held by those of its corners.
		std::array<double, 2> least, most;
		least.fill(std::numeric_limits<double>::max());
		most.fill(std::numeric_limits<double>::lowest());
		for (int32_t corner = 0; corner < 8; ++corner) {
			const PlanetPlace place = PlaceOf(
				(corner & 1) != 0 ? to[0] : from[0],
				(corner & 2) != 0 ? to[1] : from[1],
				(corner & 4) != 0 ? to[2] : from[2]
			);
			const double deep = (place[sheet.Axis] - middle[sheet.Axis]) * sheet.Sign;
			if (!(deep > Voxel)) return false;
			for (size_t side = 0; side < 2; ++side) {
				const size_t axis = (sheet.Axis + 1 + side) % 3;
				const double at = (place[axis] - middle[axis]) / deep * sheet.Steps;
				least[side] = std::min(least[side], at);
				most[side] = std::max(most[side], at);
			}
		}
		// One more point on every side, for the ground goes on between them.
		constexpr double FURTHEST = double(1 << 30);
		for (size_t side = 0; side < 2; ++side) {
			if (!(least[side] > -FURTHEST && most[side] < FURTHEST)) return false;
			first[side] = int32_t(std::floor(least[side])) - 1;
			last[side] = int32_t(std::floor(most[side])) + 2;
		}
		return true;
	}

	void GroundBounds::Lay() {
		constexpr int32_t SIDE = GrownHeights::SIDE;
		for (Sheet &sheet : Sheets) {
			sheet.Heights.resize(size_t(sheet.Count[0]) * size_t(sheet.Count[1]));
			for (int32_t row = 0; row < sheet.TileCount[1]; ++row)
				for (int32_t column = 0; column < sheet.TileCount[0]; ++column) {
					const auto &heights =
						Tiles[sheet.Tile + size_t(row) * size_t(sheet.TileCount[0]) + size_t(column)]->All();
					// Where the tile begins, counted from the first point held.
					const int32_t left = (sheet.TileFirst[0] + column) * SIDE - sheet.First[0];
					const int32_t top = (sheet.TileFirst[1] + row) * SIDE - sheet.First[1];
					const int32_t begin = std::max(left, 0), end = std::min(left + SIDE, sheet.Count[0]);
					for (int32_t y = std::max(top, 0); y < std::min(top + SIDE, sheet.Count[1]); ++y)
						std::copy_n(
							heights.data() + size_t(y - top) * SIDE + size_t(begin - left),
							end - begin,
							sheet.Heights.data() + size_t(y) * size_t(sheet.Count[0]) + size_t(begin)
						);
				}
		}
	}

	GroundBounds::Block GroundBounds::Of(const std::array<int32_t, 3> &low, int32_t side) const {
		Block block;
		const std::span<const RoundGround::Body> bodies = Ground.Bodies();
		for (size_t index = 0; index < bodies.size(); ++index)
			block.Least[index] = bodies[index].Inner, block.Most[index] = bodies[index].Outer;
		std::array<int32_t, 3> from{}, to{};
		for (size_t axis = 0; axis < 3; ++axis)
			from[axis] = low[axis] - Beside, to[axis] = low[axis] + side - 1 + Beside;
		for (const Sheet &sheet : Sheets) {
			std::array<int32_t, 2> first{}, last{};
			if (!Shadow(sheet, from, to, first, last)) continue;
			for (size_t axis = 0; axis < 2; ++axis) {
				first[axis] = std::max(first[axis] - sheet.First[axis], 0);
				last[axis] = std::min(last[axis] - sheet.First[axis], sheet.Count[axis] - 1);
			}
			double least = std::numeric_limits<double>::max(), most = std::numeric_limits<double>::lowest();
			for (int32_t y = first[1]; y <= last[1]; ++y) {
				const double *const row = sheet.Heights.data() + size_t(y) * size_t(sheet.Count[0]);
				for (int32_t x = first[0]; x <= last[0]; ++x) {
					least = std::min(least, row[x]);
					most = std::max(most, row[x]);
				}
			}
			const double margin = sheet.Margin + (most - least) * 0.1;
			const double radius = bodies[sheet.Body].Radius;
			block.Least[sheet.Body] = std::max(block.Least[sheet.Body], radius + least - margin);
			block.Most[sheet.Body] = std::min(block.Most[sheet.Body], radius + most + margin);
		}
		return block;
	}

	GroundBounds::Range GroundBounds::At(const Block &block, double x, double y, double z) const {
		const PlanetPlace place = PlaceOf(x, y, z);
		double least = std::numeric_limits<double>::max(), most = std::numeric_limits<double>::max();
		const std::span<const RoundGround::Body> bodies = Ground.Bodies();
		for (size_t index = 0; index < bodies.size(); ++index) {
			const PlanetPlace &middle = bodies[index].Middle;
			const double dx = place[0] - middle[0], dy = place[1] - middle[1], dz = place[2] - middle[2];
			const double length = std::sqrt(dx * dx + dy * dy + dz * dz);
			least = std::min(least, length - block.Most[index]);
			most = std::min(most, length - block.Least[index]);
		}
		return {float(least), float(most)};
	}

	GroundBounds::Range GroundBounds::Close(int32_t x, int32_t y, int32_t z) const {
		const PlanetPlace place = PlaceOf(x, y, z);
		double least = std::numeric_limits<double>::max(), most = std::numeric_limits<double>::max();
		const std::span<const RoundGround::Body> bodies = Ground.Bodies();
		auto sheet = Sheets.begin();
		for (size_t index = 0; index < bodies.size(); ++index) {
			const RoundGround::Body &body = bodies[index];
			PlanetPlace way{};
			for (size_t axis = 0; axis < 3; ++axis)
				way[axis] = place[axis] - body.Middle[axis];
			const double length = std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
			double inner = body.Inner, outer = body.Outer;
			if (sheet != Sheets.end() && sheet->Body == index) {
				const double scale = sheet->Steps / (way[sheet->Axis] * sheet->Sign);
				// The point before it in each row and column, and one more to every side. A corner on
				// the edge of the box may be rounded past what is held.
				const auto first = [&](size_t side) {
					const auto before = int32_t(std::floor(way[(sheet->Axis + 1 + side) % 3] * scale));
					return std::clamp(before - 1 - sheet->First[side], 0, sheet->Count[side] - 4);
				};
				const int32_t column = first(0), row = first(1);
				double low = std::numeric_limits<double>::max(), high = std::numeric_limits<double>::lowest();
				for (int32_t v = row; v < row + 4; ++v) {
					const double *const heights =
						sheet->Heights.data() + size_t(v) * size_t(sheet->Count[0]) + size_t(column);
					for (int32_t u = 0; u < 4; ++u) {
						low = std::min(low, heights[u]);
						high = std::max(high, heights[u]);
					}
				}
				const double margin = sheet->Margin + (high - low) * 0.1;
				inner = std::max(inner, body.Radius + low - margin);
				outer = std::min(outer, body.Radius + high + margin);
				++sheet;
			}
			least = std::min(least, length - outer);
			most = std::min(most, length - inner);
		}
		return {float(least), float(most)};
	}
}
