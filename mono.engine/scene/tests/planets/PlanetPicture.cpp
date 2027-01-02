// The climate of a planet as shaders read it, against what the ground itself says.

#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/PlanetPicture.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <random>
#include <vector>

using namespace engine;
using namespace engine::scene;

TEST_SUITE_ID("engine.scene.planetpicture");
TEST_DEPENDS("engine.scene.planetground");
TEST_TIER("fast");

namespace {
	struct Read {
		double Moisture = 0.0, Rock = 0.0, Waver = 0.0;
	};

	// The largest face a cube picture is read from, and where on it, as devices do it.
	struct Spot {
		uint32_t Face = 0;
		double X = 0.0, Y = 0.0;
	};
	Spot SpotOf(const PlanetPlace &way) {
		const double x = std::abs(way[0]), y = std::abs(way[1]), z = std::abs(way[2]);
		if (x >= y && x >= z) return {way[0] > 0 ? 0u : 1u, (way[0] > 0 ? -way[2] : way[2]) / x, -way[1] / x};
		if (y >= z) return {way[1] > 0 ? 2u : 3u, way[0] / y, (way[1] > 0 ? way[2] : -way[2]) / y};
		return {way[2] > 0 ? 4u : 5u, (way[2] > 0 ? way[0] : -way[0]) / z, -way[1] / z};
	}

	// Smoothed over four texels of one face.
	Read ReadAt(const std::vector<PlanetTexel> &texels, uint32_t side, const PlanetPlace &way) {
		const Spot spot = SpotOf(way);
		const double x = std::clamp((spot.X + 1.0) * 0.5 * side - 0.5, 0.0, side - 1.001);
		const double y = std::clamp((spot.Y + 1.0) * 0.5 * side - 0.5, 0.0, side - 1.001);
		const auto column = uint32_t(x), row = uint32_t(y);
		Read out;
		for (uint32_t corner = 0; corner < 4; ++corner) {
			const uint32_t right = corner & 1, down = corner >> 1;
			const double share =
				(right != 0 ? x - column : 1.0 - x + column) * (down != 0 ? y - row : 1.0 - y + row);
			const PlanetTexel &texel =
				texels[(size_t(spot.Face) * side + row + down) * side + column + right];
			out.Moisture += share * texel.Moisture / 255.0;
			out.Rock += share * texel.Rock / 255.0;
			out.Waver += share * (texel.Waver - 128.0) / 127.0 * double(PLANET_PICTURE_WAVER);
		}
		return out;
	}

	// Smooth land with every climate and rock.
	std::shared_ptr<const PlanetMap> Map() {
		PlanetMapAbout about;
		about.Side = 512, about.Lowest = -4'000.0f, about.Highest = 4'000.0f;
		std::vector<PlanetCell> cells(size_t(PlanetMap::FACES) * about.Side * about.Side);
		const auto empty = PlanetMap::Make(about, cells);
		REQUIRE(empty != nullptr);
		const auto wave = [](double at) { return uint8_t(std::lround(127.5 + 127.0 * std::sin(at))); };
		for (uint32_t cell = 0; cell < cells.size(); ++cell) {
			const PlanetPlace way = empty->WayOf(cell);
			cells[cell].Height = 40'000;
			cells[cell].Moisture = wave(way[0] * 6.0 + way[1] * 9.0);
			cells[cell].Way = uint8_t(wave(way[2] * 11.0) & 0xf0) | PlanetCell::NOWHERE;
		}
		return PlanetMap::Make(about, std::move(cells));
	}
}

TEST_CASE("the picture of a climate says what the ground says", "[planetpicture]") {
	std::mt19937 random(11);
	std::normal_distribution<double> spread;
	const auto map = Map();
	REQUIRE(map != nullptr);
	for (const bool baked : {false, true}) {
		TerrainPlanet planet;
		planet.Seed = 9;
		const auto ground = PlanetGround::Make(planet, baked ? map : nullptr);
		const uint32_t side = PlanetPictureSide(*ground);
		CHECK(side == 256);
		std::vector<PlanetTexel> texels(size_t(side) * side * 6);
		// In pieces that do not end with a face, as workers paint it.
		constexpr uint32_t ROWS = 100;
		for (uint32_t row = 0; row < side * 6; row += ROWS)
			PaintPlanetPicture(
				*ground,
				side,
				row,
				std::span(texels).subspan(size_t(row) * side, size_t(std::min(ROWS, side * 6 - row)) * side)
			);
		// The middle of a texel is the way it was painted for.
		size_t off = 0;
		for (uint32_t face = 0; face < 6; ++face)
			for (uint32_t row = 3; row < side; row += 50)
				for (uint32_t column = 5; column < side; column += 50) {
					const Spot spot = SpotOf(PlanetPictureWay(side, face, row, column));
					off += spot.Face != face || uint32_t((spot.X + 1.0) * 0.5 * side) != column ||
						   uint32_t((spot.Y + 1.0) * 0.5 * side) != row;
				}
		CHECK(off == 0);

		constexpr size_t PLACES = 20'000;
		Read most, mean;
		for (size_t place = 0; place < PLACES; ++place) {
			PlanetPlace way{spread(random), spread(random), spread(random)};
			const double length = std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
			for (double &part : way)
				part /= length;
			const double height = 500.0 * double(place % 12);
			const PlanetClimate said = ground->ClimateAt(way, height);
			const Read read = ReadAt(texels, side, way);
			const std::array<std::pair<double, std::array<double *, 2>>, 3> gaps{
				{{std::abs(read.Moisture - double(said.Moisture)), {&most.Moisture, &mean.Moisture}},
				 {std::abs(read.Rock - double(said.Rock)), {&most.Rock, &mean.Rock}},
				 {std::abs(ground->EvenTemperatureAt(way, height) + read.Waver - double(said.Temperature)),
				  {&most.Waver, &mean.Waver}}}
			};
			for (const auto &[gap, into] : gaps)
				*into[0] = std::max(*into[0], gap), *into[1] += gap / PLACES;
		}
		INFO(
			(baked ? "with a map" : "of noise")
			<< ": moisture " << mean.Moisture << " to " << most.Moisture << ", rock " << mean.Rock << " to "
			<< most.Rock << ", degrees " << mean.Waver << " to " << most.Waver
		);
		CHECK(mean.Moisture < 0.01);
		CHECK(most.Moisture < 0.09);
		CHECK(mean.Rock < 0.02);
		CHECK(most.Rock < 0.12);
		CHECK(mean.Waver < 0.05);
		CHECK(most.Waver < 0.4);
	}
}
