#include <engine/core/Assert.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/water/RoundLakes.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace engine::water {
	namespace {
		using scene::PlanetCell;
		using scene::PlanetMap;
		using scene::PlanetPlace;

		// Cells past its own that the water of a lake may come to: the map is smoothed over about two,
		// and the shore wavers by less than one.
		constexpr double LAKE_SHORE_CELLS = 3.5;
		constexpr uint32_t LAKE_MOST_SIDE = 512;

		double LakeDot(const PlanetPlace &a, const PlanetPlace &b) {
			return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
		}
		PlanetPlace LakeEven(const PlanetPlace &way) {
			const double length = std::sqrt(LakeDot(way, way));
			return {way[0] / length, way[1] / length, way[2] / length};
		}
		double LakeCellAngle(uint32_t side) {
			return 0.5 * std::numbers::pi / double(side);
		}
	}

	std::vector<RoundLake> LakesOf(const PlanetMap &map) {
		ENGINE_PROFILE_CAT("lakes of a planet", core::ProfileCategory::Terrain);
		const std::span<const PlanetCell> cells = map.Cells();
		const uint32_t side = map.About().Side;
		std::vector<bool> known(cells.size());
		std::vector<uint32_t> own;
		std::vector<RoundLake> lakes;
		for (uint32_t start = 0; start < cells.size(); ++start) {
			if (!cells[start].IsLake() || known[start]) continue;
			own.assign(1, start);
			known[start] = true;
			PlanetPlace sum{};
			for (size_t next = 0; next < own.size(); ++next) {
				const PlanetPlace way = map.WayOf(own[next]);
				for (size_t axis = 0; axis < 3; ++axis)
					sum[axis] += way[axis];
				for (uint32_t to = 0; to < 8; ++to) {
					const uint32_t beside = PlanetMap::Beside(side, own[next], to);
					if (beside == PlanetMap::NO_CELL || known[beside] || !cells[beside].IsLake() ||
						cells[beside].Water != cells[start].Water)
						continue;
					known[beside] = true;
					own.push_back(beside);
				}
			}
			RoundLake lake;
			// One that goes all round the ball has no middle.
			lake.Middle = LakeDot(sum, sum) > 1.0e-12 ? LakeEven(sum) : map.WayOf(start);
			lake.Level = map.WaterOf(cells[start]);
			lake.Cells = uint32_t(own.size());
			double least = 1.0;
			for (const uint32_t cell : own)
				least = std::min(least, LakeDot(lake.Middle, map.WayOf(cell)));
			const double angle =
				std::acos(std::clamp(least, -1.0, 1.0)) + LAKE_SHORE_CELLS * LakeCellAngle(side);
			lake.Reach = std::sin(std::min(angle, 0.5 * std::numbers::pi));
			lakes.push_back(lake);
		}
		std::ranges::stable_sort(lakes, std::ranges::greater{}, &RoundLake::Reach);
		return lakes;
	}

	LakeAxes AxesOf(const RoundLake &lake) {
		const PlanetPlace &up = lake.Middle;
		// Beside the axis of the ball that is furthest from the middle.
		const PlanetPlace along =
			std::abs(up[1]) < 0.7 ? PlanetPlace{0.0, 1.0, 0.0} : PlanetPlace{1.0, 0.0, 0.0};
		LakeAxes axes;
		axes.X = LakeEven(
			{along[1] * up[2] - along[2] * up[1],
			 along[2] * up[0] - along[0] * up[2],
			 along[0] * up[1] - along[1] * up[0]}
		);
		axes.Z = {
			axes.X[1] * up[2] - axes.X[2] * up[1],
			axes.X[2] * up[0] - axes.X[0] * up[2],
			axes.X[0] * up[1] - axes.X[1] * up[0]
		};
		return axes;
	}

	uint32_t LakeMaskSide(const RoundLake &lake, const PlanetMap &map) {
		const double cells = 2.0 * std::asin(std::min(lake.Reach, 1.0)) / LakeCellAngle(map.About().Side);
		return uint32_t(std::clamp(std::ceil(4.0 * cells), 8.0, double(LAKE_MOST_SIDE)));
	}

	void PaintLakeMask(
		const scene::PlanetGround &ground,
		const RoundLake &lake,
		uint32_t side,
		uint32_t first,
		std::span<uint8_t> out
	) {
		ENGINE_ASSERT(side > 0 && out.size() % side == 0);
		const LakeAxes axes = AxesOf(lake);
		for (size_t index = 0; index < out.size(); ++index) {
			const uint32_t row = first + uint32_t(index / side), column = uint32_t(index % side);
			const double x = ((column + 0.5) / side * 2.0 - 1.0) * lake.Reach;
			const double z = ((row + 0.5) / side * 2.0 - 1.0) * lake.Reach;
			out[index] = 0;
			const double left = 1.0 - x * x - z * z;
			if (left <= 0.0) continue;
			const double y = std::sqrt(left);
			PlanetPlace way;
			for (size_t axis = 0; axis < 3; ++axis)
				way[axis] = axes.X[axis] * x + lake.Middle[axis] * y + axes.Z[axis] * z;
			const scene::PlanetLake here = ground.LakeAt(way);
			// Another lake near by has another level.
			if (here.Share <= 0.0 || std::abs(here.Level - lake.Level) > 1.0e-3) continue;
			out[index] = uint8_t(std::lround(std::min(here.Share, 1.0) * 255.0));
		}
	}
}
