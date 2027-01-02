// What falls round a planet, as a server and a script ask for it: `PlanetCloudsGpu.cpp` holds it against
// the clouds that are drawn.

#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/PlanetWeather.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>
#include <thread>
#include <vector>

using namespace engine;
using namespace engine::scene;

TEST_SUITE_ID("engine.scene.planetweather")
TEST_DEPENDS("engine.scene.planetground")
TEST_TIER("fast")

namespace {
	// Without a map: the one of the demo takes half a minute to lay its rivers, and a bake is not the
	// same on every machine.
	std::shared_ptr<const PlanetGround> Noise() {
		static const std::shared_ptr<const PlanetGround> GROUND = PlanetGround::Make({}, nullptr);
		return GROUND;
	}

	// Half of its land is a desert and half a forest, with sea between them.
	std::shared_ptr<const PlanetGround> Halves() {
		PlanetMapAbout about;
		about.Side = 64, about.Lowest = -4'000.0f, about.Highest = 4'000.0f;
		std::vector<PlanetCell> cells(size_t(PlanetMap::FACES) * about.Side * about.Side);
		const auto plain = PlanetMap::Make(about, cells);
		REQUIRE(plain != nullptr);
		for (uint32_t cell = 0; cell < cells.size(); ++cell) {
			const PlanetPlace way = plain->WayOf(cell);
			const bool land = std::abs(way[0]) > 0.3;
			cells[cell].Height = land ? 36'000 : 16'000;
			cells[cell].Water = land ? PlanetCell::NO_WATER : PlanetCell::SEA;
			cells[cell].Moisture = way[0] > 0.0 ? 8 : 200;
		}
		auto map = PlanetMap::Make(about, std::move(cells));
		REQUIRE(map != nullptr);
		return PlanetGround::Make({}, std::move(map));
	}

	// The sky of the demo `Planet`.
	Environment Sky(double seconds) {
		Environment sky;
		sky.Planets.Count = 1;
		sky.HasClouds = true;
		sky.CloudLayer = {};
		sky.CloudLayer.Cover = 0.36f;
		sky.CloudLayer.WindSpeed = 12.0f;
		sky.CloudTime = seconds;
		return sky;
	}

	PlanetPlace WayOf(double latitude, double longitude) {
		const double up = latitude * std::numbers::pi / 180.0, round = longitude * std::numbers::pi / 180.0;
		return {std::cos(up) * std::sin(round), std::sin(up), std::cos(up) * std::cos(round)};
	}

	// Spread evenly over a ball.
	PlanetPlace Spread(size_t index, size_t count) {
		const double y = 1.0 - 2.0 * (double(index) + 0.5) / double(count);
		const double aside = std::sqrt(1.0 - y * y), round = double(index) * 2.399963;
		return {aside * std::sin(round), y, aside * std::cos(round)};
	}
}

TEST_CASE("rain and snow round a planet follow its climate and its clouds", "[planetweather]") {
	const auto land = Halves();
	constexpr size_t PLACES = 8'000;
	struct Kind {
		size_t Places = 0, Wet = 0;
		double Fell = 0.0;
	} desert, forest, all;
	size_t snows = 0, rains = 0;
	for (const double seconds : {0.0, 7'000.0, 90'000.0}) {
		const auto weather = PlanetWeather::Of(Sky(seconds), land->Planet(), land);
		REQUIRE(weather);
		for (size_t index = 0; index < PLACES; ++index) {
			const PlanetPlace way = Spread(index, PLACES);
			const double height = std::max(land->HeightAt(way, 100.0), 0.0);
			const PlanetWeatherAt at = weather->At(way, height);
			const PlanetClimate climate = land->ClimateAt(way, height);
			const float falls = at.MillimetresPerHour();
			INFO("place " << index << " at " << seconds << " s, " << climate.Temperature << " degrees");
			REQUIRE(falls >= 0.0f);
			REQUIRE(falls <= PLANET_RAIN_MILLIMETRES_PER_HOUR);
			// Never out of a clear sky.
			if (falls > 0.0f) REQUIRE(at.Cloud > 0.5f);
			if (climate.Temperature > PLANET_SNOW_CELSIUS[1]) REQUIRE(at.SnowMillimetresPerHour == 0.0f);
			if (climate.Temperature < PLANET_SNOW_CELSIUS[0]) REQUIRE(at.RainMillimetresPerHour == 0.0f);
			snows += at.SnowMillimetresPerHour > 0.1f, rains += at.RainMillimetresPerHour > 0.1f;
			const auto count = [&](Kind &kind) {
				++kind.Places, kind.Wet += falls > 0.1f, kind.Fell += falls;
			};
			count(all);
			if (height > 0.0 && climate.Moisture < 0.15f) count(desert);
			if (height > 0.0 && climate.Moisture > 0.5f) count(forest);
			// Over the clouds nothing falls, and on the way up through them it ends little by little.
			REQUIRE(weather->At(way, 12'000.0).MillimetresPerHour() == 0.0f);
		}
	}
	INFO(
		"of " << all.Places << " places " << all.Wet << " are wet, " << rains << " by rain, " << snows
			  << " by snow"
	);
	INFO("deserts " << desert.Wet << " of " << desert.Places << ", " << desert.Fell << " mm/h in all");
	INFO("forests " << forest.Wet << " of " << forest.Places << ", " << forest.Fell << " mm/h in all");
	CHECK(double(all.Wet) > 0.03 * double(all.Places));
	CHECK(double(all.Wet) < 0.2 * double(all.Places));
	CHECK(rains > 100);
	CHECK(snows > 100);
	CHECK(desert.Places > 400);
	CHECK(forest.Places > 400);
	CHECK(desert.Fell / double(desert.Places) < 0.05 * forest.Fell / double(forest.Places));
}

TEST_CASE("every machine and every order of asking gives the same weather", "[planetweather]") {
	TerrainPlanet planet;
	const auto land = PlanetGround::Make(planet, nullptr);
	constexpr size_t PLACES = 1'600;
	const auto ask = [&](bool backwards) {
		std::vector<PlanetWeatherAt> out(PLACES);
		const auto weather = PlanetWeather::Of(Sky(12'345.678), planet, land);
		REQUIRE(weather);
		for (size_t index = 0; index < PLACES; ++index) {
			const size_t place = backwards ? PLACES - 1 - index : index;
			out[place] = weather->At(Spread(place, PLACES), 0.0);
		}
		return out;
	};
	const auto here = ask(false), again = ask(true);
	CHECK(here == again);
	// Another client, which joined later and has been elsewhere.
	std::vector<PlanetWeatherAt> there;
	std::thread([&] {
		(void)PlanetWeather::Of(Sky(99.0), planet, land)->At({0, 1, 0}, 0.0);
		there = ask(true);
	}).join();
	CHECK(here == there);
	uint64_t bits = 1;
	for (const PlanetWeatherAt &at : here)
		for (const float value :
			 {at.Cover, at.Tall, at.Cloud, at.RainMillimetresPerHour, at.SnowMillimetresPerHour})
			bits = (bits ^ std::bit_cast<uint32_t>(value)) * 0x100000001b3ull;
	// What another compiler or processor must find too.
	CHECK(bits == 0x55e34f62d460d1f4ull);

	// Another seed, of the planet or of its clouds, is other weather.
	const auto apart = [&](const Environment &sky, const TerrainPlanet &body) {
		const auto weather = PlanetWeather::Of(sky, body, land);
		size_t others = 0;
		for (size_t place = 0; place < 400; ++place)
			others += !(weather->At(Spread(place * 4, PLACES), 0.0) == here[place * 4]);
		return others;
	};
	Environment sky = Sky(12'345.678);
	CHECK(apart(sky, planet) == 0);
	sky.CloudVolume.Seed += 1;
	CHECK(apart(sky, planet) > 250);
	planet.Seed += 1;
	CHECK(apart(Sky(12'345.678), planet) > 250);
}

TEST_CASE("weather round a planet has no steps, in place or in time", "[planetweather]") {
	const auto land = Noise();
	const auto weather = PlanetWeather::Of(Sky(7'000.0), land->Planet(), land);
	REQUIRE(weather);
	size_t showers = 0;
	const auto smooth = [&](float before, float after, double most) {
		REQUIRE(std::abs(after - before) < most);
	};
	// Walks of 6 km in steps of 10 m, one of them over an edge of the cube and one through its corner.
	std::vector<PlanetPlace> starts{WayOf(1.0, 44.98), WayOf(35.2, 44.98)};
	for (size_t index = 0; index < 20'000 && starts.size() < 24; ++index)
		if (weather->At(Spread(index, 20'000), 0.0).MillimetresPerHour() > 4.0f)
			starts.push_back(Spread(index, 20'000));
	for (const PlanetPlace &start : starts) {
		float before = -1.0f;
		bool dry = false, wet = false;
		for (int step = 0; step < 600; ++step) {
			PlanetPlace way{start[0] + step * 0.6e-5, start[1] + step * 0.3e-5, start[2] - step * 0.7e-5};
			const double length = std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
			for (double &lane : way)
				lane /= length;
			const float falls = weather->At(way, 0.0).MillimetresPerHour();
			dry |= falls == 0.0f, wet |= falls > 2.0f;
			if (before >= 0.0f) {
				INFO("step " << step << ": " << before << " to " << falls << " mm/h");
				smooth(before, falls, 4.0);
			}
			before = falls;
		}
		showers += dry && wet;
	}
	// Some of them walked out of a shower.
	CHECK(showers > 3);

	// Standing still, over the changes of the picture each eight seconds.
	const auto falls = [&](double seconds, const PlanetPlace &way) {
		return PlanetWeather::Of(Sky(seconds), land->Planet(), land)->At(way, 0.0).MillimetresPerHour();
	};
	for (size_t place = 2; place < 8; ++place) {
		float before = falls(7'000.0, starts[place]);
		for (int step = 1; step < 200; ++step) {
			const float after = falls(7'000.0 + step * 0.5, starts[place]);
			INFO("half second " << step << ": " << before << " to " << after << " mm/h");
			smooth(before, after, 3.0);
			before = after;
		}
	}
}

TEST_CASE("an author has the rain round a planet in hand", "[planetweather]") {
	TerrainPlanet planet;
	const auto land = PlanetGround::Make(planet, nullptr);
	Environment sky = Sky(500.0);
	PlanetPlace way{};
	const auto falls = [&] {
		return PlanetWeather::Of(sky, planet, land)->At(way, 0.0).MillimetresPerHour();
	};
	for (size_t index = 0; index < 20'000; ++index)
		if (way = Spread(index, 20'000); falls() > 2.0f) break;
	const float usual = falls();
	REQUIRE(usual > 2.0f);
	sky.Rain.Strength = 0.5f;
	CHECK(std::abs(falls() - 0.5f * usual) < 1e-4f * usual);
	sky.Rain.Enabled = false;
	CHECK(falls() == 0.0f);
	// The clouds stay.
	CHECK(PlanetWeather::Of(sky, planet, land)->At(way, 0.0).Cloud > 0.5f);
	CHECK(Clamped(CloudRain{.Strength = 9.0f}).Strength == 4.0f);
	CHECK(Clamped(CloudRain{.Strength = -1.0f}).Strength == 0.0f);
	CHECK(Clamped(CloudRain{.Strength = NAN}).Strength == 1.0f);

	const auto none = [&](auto &&change) {
		Environment other = Sky(500.0);
		TerrainPlanet body = planet;
		change(other, body);
		return !PlanetWeather::Of(other, body, land).has_value();
	};
	CHECK_FALSE(none([](Environment &, TerrainPlanet &) {}));
	CHECK(none([](Environment &other, TerrainPlanet &) { other.Planets.Count = 0; }));
	CHECK(none([](Environment &other, TerrainPlanet &) { other.HasClouds = false; }));
	CHECK(none([](Environment &other, TerrainPlanet &) { other.CloudLayer.Enabled = false; }));
	CHECK(none([](Environment &other, TerrainPlanet &) { other.CloudLayer.Cover = 0.0f; }));
	CHECK(none([](Environment &other, TerrainPlanet &) { other.HasWeatherCompute = true; }));
	CHECK(none([](Environment &, TerrainPlanet &body) { body.HasAir = false; }));
}
