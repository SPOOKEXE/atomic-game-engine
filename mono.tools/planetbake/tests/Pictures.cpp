// The pictures a bake is judged by show the land, the sea and the sky where they are.

#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <planetbake/Pictures.hpp>
#include <set>
#include <string>
#include <vector>

TEST_SUITE_ID("tools.planetbake")
TEST_DEPENDS("engine.scene.planetground")
TEST_DEPENDS("engine.scene.planetmap")

using namespace engine::scene;
using namespace planetbake;

namespace {
	// Land round +Z with a mountain on it, and sea everywhere else.
	std::shared_ptr<const PlanetMap> OneLand() {
		const PlanetMapAbout about{.Side = 64, .Lowest = -4000.0f, .Highest = 4000.0f};
		std::vector<PlanetCell> cells(size_t(6) * about.Side * about.Side);
		const auto level = PlanetMap::Make(about, cells);
		for (uint32_t at = 0; at < cells.size(); ++at) {
			const double near = level->WayOf(at)[2];
			const bool land = near > 0.7;
			const double metres = land ? 300.0 + 3000.0 * std::max(near - 0.95, 0.0) / 0.05 : -3000.0;
			cells[at] = {
				.Height = uint16_t((metres + 4000.0) / 8000.0 * 65535.0),
				.Water = land ? PlanetCell::NO_WATER : PlanetCell::SEA,
				.Moisture = 128
			};
		}
		return PlanetMap::Make(about, std::move(cells));
	}

	struct Colour {
		int Red, Green, Blue;
	};
	Colour At(const Picture &picture, uint32_t x, uint32_t y) {
		const std::byte *pixel = picture.Pixels.data() + size_t(4) * (y * picture.Width + x);
		return {int(pixel[0]), int(pixel[1]), int(pixel[2])};
	}
}

TEST_CASE("pictures of a planet show its land, its sea and the sky", "[planetbake][tool]") {
	const auto map = OneLand();
	REQUIRE(map != nullptr);
	const auto ground = PlanetGround::Make(TerrainPlanet{}, map);
	const PlanetPlace out = WayAt(0.0, 0.0);
	CHECK(out[2] == 1.0);
	CHECK(WayAt(90.0, 0.0)[1] == 1.0);

	constexpr uint32_t SIDE = 96;
	const auto land = DrawGlobe(*ground, {}, {"front", 0.0, 0.0}, Layer::Land, SIDE);
	const auto sea = DrawGlobe(*ground, {}, {"back", 0.0, 180.0}, Layer::Land, SIDE);
	REQUIRE(land.Pixels.size() == size_t(4) * SIDE * SIDE);
	REQUIRE(sea.Pixels.size() == land.Pixels.size());
	const Colour shore = At(land, SIDE / 2, SIDE / 2 + 12), deep = At(sea, SIDE / 2, SIDE / 2 + 12);
	CHECK(deep.Blue > deep.Red);
	CHECK(shore.Red > deep.Red);
	// Beside the ball there is nothing, and it is opaque like the rest.
	const Colour space = At(land, 0, 0);
	CHECK(space.Red + space.Green + space.Blue < 60);
	for (size_t at = 3; at < land.Pixels.size(); at += 4)
		REQUIRE(land.Pixels[at] == std::byte{255});
	CHECK(land.Pixels == DrawGlobe(*ground, {}, {"front", 0.0, 0.0}, Layer::Land, SIDE).Pixels);

	std::set<std::vector<std::byte>> views;
	for (const View &view : VIEWS)
		views.insert(DrawGlobe(*ground, {}, view, Layer::Land, 48).Pixels);
	CHECK(views.size() >= 5);

	// Over the land the ground fills the lower half and the sky the upper.
	Flight flight;
	flight.Pitch = 5.0;
	const auto air = DrawFlight(*ground, flight, 96, 64);
	REQUIRE(air.Pixels.size() == size_t(4) * 96 * 64);
	const Colour sky = At(air, 48, 2), below = At(air, 48, 62);
	CHECK(sky.Blue > below.Blue);

	CHECK(Outline(*map).size() > 40);
	std::set<std::string> names;
	for (const Stop &stop : Tour(*map)) {
		INFO(stop.Name);
		CHECK(names.insert(stop.Name).second);
		CHECK(std::abs(stop.From.Latitude) <= 90.0);
		CHECK(std::abs(stop.From.Longitude) <= 180.0);
	}
	CHECK(names.size() >= 4);
}
