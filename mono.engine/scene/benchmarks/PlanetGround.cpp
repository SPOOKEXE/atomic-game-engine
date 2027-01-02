// What one height of a round body costs, and what a coarse mesh of it saves. A chunk asks for
// some hundreds, and a player who lands for thousands of chunks. And what a dig costs there: its
// bricks have thousands of corners, and round ground has a height for each.

#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/terrain/RoundGround.hpp>
#include <engine/scene/terrain/TerrainVolume.hpp>
#include <engine/testing/Bench.hpp>

#include <array>
#include <cmath>
#include <memory>
#include <vector>

TEST_SUITE_ID("engine.scene.bench.planet-ground")

using namespace engine;

namespace {
	constexpr int SIDE = 100;

	// Land everywhere, folded, with hills as steep as a map's: nothing is left out for being
	// level or under the sea.
	const std::shared_ptr<const scene::PlanetGround> &Land() {
		static const auto GROUND = [] {
			scene::TerrainPlanet planet;
			planet.Radius = 60'000.0f, planet.Relief = 3'000.0f;
			scene::PlanetMapAbout about;
			about.Side = 64, about.Radius = planet.Radius;
			about.Lowest = 0.0f, about.Highest = 6'553.5f;
			std::vector<scene::PlanetCell> cells(size_t(6) * 64 * 64);
			const auto plain = scene::PlanetMap::Make(about, cells);
			const auto ball = scene::PlanetGround::Make(planet, nullptr);
			for (uint32_t cell = 0; cell < cells.size(); ++cell) {
				cells[cell].Height = uint16_t((ball->HeightAt(plain->WayOf(cell)) + 3'100.0) * 10.0);
				cells[cell].Moisture = uint8_t(cell % 64), cells[cell].Way = uint8_t(cell % 16 << 4 | 8);
				cells[cell].Fold = 7 << 5 | 3;
			}
			return scene::PlanetGround::Make(planet, scene::PlanetMap::Make(about, std::move(cells)));
		}();
		return GROUND;
	}

	void Heights(double cell) {
		const scene::PlanetGround &ground = *Land();
		double sum = 0.0;
		for (int z = 0; z < SIDE; ++z)
			for (int x = 0; x < SIDE; ++x) {
				const double right = x * 1.0e-3, up = z * 1.0e-3;
				const double out = 1.0 / std::sqrt(1.0 + right * right + up * up);
				sum += ground.HeightAt({right * out, up * out, out}, cell);
			}
		testing::Consume(sum);
	}

	// The same places as `Heights` asks for, a row at a time.
	void HeightsTogether(double cell) {
		const scene::PlanetGround &ground = *Land();
		std::array<scene::PlanetPlace, SIDE> ways;
		std::array<double, SIDE> heights;
		double sum = 0.0;
		for (int z = 0; z < SIDE; ++z) {
			for (int x = 0; x < SIDE; ++x) {
				const double right = x * 1.0e-3, up = z * 1.0e-3;
				const double out = 1.0 / std::sqrt(1.0 + right * right + up * up);
				ways[size_t(x)] = {right * out, up * out, out};
			}
			ground.HeightsAt(ways, cell, heights);
			for (const double height : heights)
				sum += height;
		}
		testing::Consume(sum);
	}

	float Hill(const void *, double x, double z) {
		return float(9.0 * std::sin(x * 0.05) * std::cos(z * 0.043));
	}

	// Digs balls into the surface, or makes another edit of them, each `step` metres on from the
	// last. What comes out is thrown away.
	// The benches start no workers, so it is what all threads of a game do together.
	void
	Dig(bool round,
		float size,
		double step,
		int count,
		scene::TerrainEditKind kind = scene::TerrainEditKind::Subtract) {
		static const auto GROUND = [] {
			scene::PlanetSet set;
			set.Count = 1, set.Bodies[0].Planet.Radius = 60'000.0f;
			return scene::RoundGround::Make(set, {&Land(), 1});
		}();
		// Goes on from call to call, for what was dug once is known.
		static double along = 0.0;
		const scene::TerrainField field{
			round ? nullptr : Hill, nullptr, nullptr, 1.0f, nullptr, round ? GROUND.get() : nullptr
		};
		std::vector<scene::TerrainPlacedBrick> made;
		size_t bricks = 0;
		for (int dig = 0; dig < count; ++dig) {
			along += step;
			std::array<double, 3> place{along, Hill(nullptr, along, 0.0), 0.0};
			if (round) {
				const double angle = along / 60'000.0;
				const scene::PlanetPlace way{std::sin(angle), 0.1 * std::cos(angle), std::cos(angle)};
				const double length = std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
				const scene::PlanetPlace out{way[0] / length, way[1] / length, way[2] / length};
				const double far = 60'000.0 + Land()->HeightAt(out);
				place = {out[0] * far, out[1] * far, out[2] * far};
			}
			scene::WorkOutTerrainEdit(
				field, {.Kind = kind, .Centre = place, .Extent = {size, size, size}, .Material = 3}, made
			);
			bricks += made.size();
		}
		testing::Consume(bricks);
	}
}

BENCH_PER_ITEM("height of a planet with a map", SIDE *SIDE) {
	Heights(0.0);
}

BENCH_PER_ITEM("height of a planet with a map, for cells of 256 m", SIDE *SIDE) {
	Heights(256.0);
}

BENCH_PER_ITEM("height of a planet with a map, a hundred together", SIDE *SIDE) {
	HeightsTogether(0.0);
}

BENCH("dig a ball of 4 m into flat ground", 64) {
	Dig(false, 4.0f, 64.0, 64);
}

BENCH("dig a ball of 4 m into a planet where nobody dug", 64) {
	Dig(true, 4.0f, 64.0, 64);
}

BENCH("dig a ball of 4 m into a planet beside the last one", 64) {
	Dig(true, 4.0f, 2.0, 64);
}

BENCH("dig a ball of 100 m into flat ground", 1) {
	Dig(false, 100.0f, 400.0, 1);
}

BENCH("dig a ball of 100 m into a planet where nobody dug", 1) {
	Dig(true, 100.0f, 400.0, 1);
}

BENCH("flatten a ball of 25 m on a planet", 4) {
	Dig(true, 25.0f, 40.0, 4, scene::TerrainEditKind::Flatten);
}

BENCH("build a ball of 25 m of its own material on a planet", 4) {
	Dig(true, 25.0f, 40.0, 4, scene::TerrainEditKind::Add);
}
