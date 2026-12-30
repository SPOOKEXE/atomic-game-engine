// What one height of a round body costs, and what a coarse mesh of it saves. A chunk asks for
// some hundreds, and a player who lands for thousands of chunks.

#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/testing/Bench.hpp>

#include <cmath>
#include <vector>

TEST_SUITE_ID("engine.scene.bench.planet-ground")

using namespace engine;

namespace {
	constexpr int SIDE = 100;

	// Land everywhere, folded, with hills as steep as a map's: nothing is left out for being
	// level or under the sea.
	const scene::PlanetGround &Ground() {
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
		return *GROUND;
	}

	void Heights(double cell) {
		const scene::PlanetGround &ground = Ground();
		double sum = 0.0;
		for (int z = 0; z < SIDE; ++z)
			for (int x = 0; x < SIDE; ++x) {
				const double right = x * 1.0e-3, up = z * 1.0e-3;
				const double out = 1.0 / std::sqrt(1.0 + right * right + up * up);
				sum += ground.HeightAt({right * out, up * out, out}, cell);
			}
		testing::Consume(sum);
	}
}

BENCH_PER_ITEM("height of a planet with a map", SIDE *SIDE) {
	Heights(0.0);
}

BENCH_PER_ITEM("height of a planet with a map, for cells of 256 m", SIDE *SIDE) {
	Heights(256.0);
}
