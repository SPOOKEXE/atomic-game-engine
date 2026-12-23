#include <engine/scene/terrain/TerrainLevels.hpp>

#include <algorithm>
#include <cmath>

namespace engine::scene {
	namespace {
		struct LevelWalk {
			const std::array<double, 3> &Eye;
			const TerrainReach &Reach;
			std::vector<TerrainChunkKey> &Out;

			void Visit(const TerrainChunkKey &key) const {
				const double side = double(TERRAIN_CHUNK_CELLS) * TerrainCellSize(Reach.VoxelSize, key.Level);
				const std::array<double, 3> low{key.X * side, key.Y * side, key.Z * side};
				// A cell of slack, because a chunk makes the edges on its border.
				const double slack = side / TERRAIN_CHUNK_CELLS;
				if (low[1] > Reach.Highest + slack || low[1] + side < Reach.Lowest - slack) return;
				double away = 0.0, across = 0.0;
				for (size_t axis = 0; axis < 3; ++axis) {
					const double off = std::max({low[axis] - Eye[axis], Eye[axis] - (low[axis] + side), 0.0});
					away = std::max(away, off);
					if (axis != 1) across = std::max(across, off);
				}
				if (across > Reach.Distance) return;
				if (key.Level == 0 || away >= double(std::max(Reach.Detail, 1.0f)) * side) {
					Out.push_back(key);
					return;
				}
				for (int32_t part = 0; part < 8; ++part)
					Visit(
						{key.X * 2 + (part & 1),
						 key.Y * 2 + ((part >> 1) & 1),
						 key.Z * 2 + ((part >> 2) & 1),
						 uint8_t(key.Level - 1)}
					);
			}
		};
	}

	void SelectTerrainChunks(
		const std::array<double, 3> &eye, const TerrainReach &reach, std::vector<TerrainChunkKey> &out
	) {
		out.clear();
		if (!(reach.VoxelSize > 0.0f) || !(reach.Distance > 0.0) || !(reach.Highest >= reach.Lowest)) return;
		for (const double part : eye)
			if (!std::isfinite(part) || std::abs(part) > 1e9) return;
		const double detail = std::max(reach.Detail, 1.0f);
		uint8_t top = 0;
		const auto side = [&] { return double(TERRAIN_CHUNK_CELLS) * TerrainCellSize(reach.VoxelSize, top); };
		while (top + 1 < TERRAIN_LEVELS && side() * detail < reach.Distance)
			++top;
		const LevelWalk walk{eye, reach, out};
		const auto cell = [&](double at) { return int32_t(std::floor(at / side())); };
		for (int32_t z = cell(eye[2] - reach.Distance); z <= cell(eye[2] + reach.Distance); ++z)
			for (int32_t y = cell(reach.Lowest); y <= cell(reach.Highest); ++y)
				for (int32_t x = cell(eye[0] - reach.Distance); x <= cell(eye[0] + reach.Distance); ++x)
					walk.Visit({x, y, z, top});
		std::ranges::sort(out);
	}

	TerrainSurroundings
	TerrainSurroundingsOf(std::span<const TerrainChunkKey> selected, const TerrainChunkKey &key) {
		TerrainSurroundings around = TerrainSurroundings::Uniform(key.Level);
		const auto has = [&](const TerrainChunkKey &wanted) {
			return std::ranges::binary_search(selected, wanted);
		};
		for (int32_t z = -1; z <= 1; ++z)
			for (int32_t y = -1; y <= 1; ++y)
				for (int32_t x = -1; x <= 1; ++x) {
					const TerrainChunkKey beside{key.X + x, key.Y + y, key.Z + z, key.Level};
					if (has(beside)) continue;
					if (key.Level + 1 < TERRAIN_LEVELS &&
						has({beside.X >> 1, beside.Y >> 1, beside.Z >> 1, uint8_t(key.Level + 1)})) {
						around.At(x, y, z) = uint8_t(key.Level + 1);
						continue;
					}
					if (key.Level == 0) continue;
					// Some child of the place may lie past the heights the walk keeps, so
					// any of them says it is split.
					for (int32_t part = 0; part < 8; ++part)
						if (has(
								{beside.X * 2 + (part & 1),
								 beside.Y * 2 + ((part >> 1) & 1),
								 beside.Z * 2 + ((part >> 2) & 1),
								 uint8_t(key.Level - 1)}
							)) {
							around.At(x, y, z) = uint8_t(key.Level - 1);
							break;
						}
				}
		return around;
	}
}
