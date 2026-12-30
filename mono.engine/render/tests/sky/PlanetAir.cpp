// The numbers of the air of a planet: the formulas against plain sums, and what the properties of
// `Atmosphere` do to them.

#include "AirSums.hpp"
#include "terrain/TerrainDevice.hpp"

#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/terrain/RoundGround.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <numbers>

TEST_SUITE_ID("engine.render.planetair")
TEST_DEPENDS("engine.scene.planets")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	scene::WorldLighting Lit(float radius, bool air = true) {
		scene::WorldLighting lighting;
		lighting.Direct = {1, 1, 1};
		lighting.Direction = {0, -1, 0};
		scene::PlanetSet &planets = lighting.EnvironmentState.Planets;
		planets.Bodies[0].Planet.Radius = radius;
		planets.Bodies[0].Planet.HasAir = air;
		planets.Bodies[0].Middle = {0.0, -double(radius), 0.0};
		planets.Count = 1;
		return lighting;
	}

	double Most(const glm::dvec3 &value) {
		return std::max({std::abs(value.x), std::abs(value.y), std::abs(value.z)});
	}
}

TEST_CASE("the formula for what the air leaves of the sun is its plain sum", "[render][planet]") {
	struct Case {
		float Radius;
		double Slack;
	};
	// A small body is all curve, and there the formula knows it less well.
	for (const Case &of : {Case{6'371'000.0f, 0.006}, {1'000'000.0f, 0.008}, {50'000.0f, 0.02}}) {
		const AirNumbers air = AirNumbersOf({}, {.Radius = of.Radius});
		REQUIRE(air.Top > 0.0);
		double worst = 0.0;
		for (const double share : {0.0, 0.01, 0.05, 0.2, 0.6})
			for (const double over : {0.02, 0.05, 0.1, 0.3, 0.6, 1.0}) {
				const double altitude = share * air.Top;
				const double dip =
					std::sqrt(altitude * (2.0 * air.Radius + altitude)) / (air.Radius + altitude);
				const double level = std::min(over - dip, 1.0);
				const double apart =
					Most(SunThroughAir(air, altitude, level) - LeavesSummed(air, altitude, level, 4000));
				INFO("radius " << of.Radius << ", " << altitude << " m, sun " << level << ": " << apart);
				CHECK(apart < of.Slack);
				worst = std::max(worst, apart);
			}
		CAPTURE(of.Radius, worst);
		// Under the horizon there is none.
		CHECK(Most(SunThroughAir(air, 0.0, -0.01)) == 0.0);
	}
}

TEST_CASE("the sun goes red as it sets and the sky goes dark after it", "[render][planet]") {
	const auto here = [](double sine, float metres) {
		scene::WorldLighting lighting = Lit(1'000'000.0f);
		lighting.Direction = {-float(std::sqrt(1.0 - sine * sine)), -float(sine), 0.0f};
		return PlaceRowsOf(lighting, {0.0f, metres, 0.0f});
	};
	const glm::vec4 noon = here(1.0, 2.0f).SunHere(), low = here(0.02, 2.0f).SunHere();
	CHECK(noon.r > 0.8f);
	CHECK(noon.b > 0.6f);
	CHECK(low.r > 3.0f * low.g);
	CHECK(low.g > 3.0f * low.b);
	CHECK(here(-0.02, 2.0f).SunHere().r == 0.0f);
	// High up it is still day there: the horizon lies lower.
	CHECK(here(-0.02, 10'000.0f).SunHere().r > 0.2f);
	float last = 2.0f;
	for (const double sine : {1.0, 0.5, 0.2, 0.05, 0.0, -0.05, -0.1, -0.2, -0.35}) {
		const float sky = here(sine, 2.0f).SkyHere().b;
		INFO("sun at " << sine << ": " << sky);
		CHECK(sky < last);
		CHECK(sky >= 0.0f);
		last = sky;
	}
	CHECK(last < 1e-3f);
	// Skylight goes with the air that gives it.
	CHECK(here(1.0, 60'000.0f).SkyHere().b < 0.01f);
	CHECK(here(1.0, 2.0f).SkyHere().b > 0.8f);
}

TEST_CASE("a flat world and a body without air keep the light as it is given", "[render][planet]") {
	scene::WorldLighting flat;
	flat.Direct = {0.4f, 0.3f, 0.2f};
	const PlaceRows none = PlaceRowsOf(flat, {3, 40, 5});
	CHECK(none.Up() == glm::vec3(0, 1, 0));
	CHECK(none.Head[0].w == 0.0f);
	CHECK(none.Head[1].w == 40.0f);
	CHECK(glm::vec3(none.SunHere()) == glm::vec3(1.0f));
	CHECK(glm::vec3(none.SkyHere()) == glm::vec3(1.0f));
	CHECK(none.WithAirBefore().Head[8].w == 0.0f);

	const PlaceRows moon = PlaceRowsOf(Lit(200'000.0f, false), {0, 2, 0});
	CHECK(moon.Head[0].w == 200'000.0f);
	CHECK(moon.Head[3].w == 0.0f);
	CHECK(glm::vec3(moon.SunHere()) == glm::vec3(1.0f));
	CHECK(glm::vec3(moon.SkyHere()) == glm::vec3(0.0f));
	CHECK(moon.WithAirBefore().Head[8].w == 0.0f);

	// The far side of a body, the origin of the world being there: up is down.
	scene::WorldLighting under = Lit(1'000'000.0f);
	under.EnvironmentState.Planets.Bodies[0].Middle = {0.0, 1'000'000.0, 0.0};
	const PlaceRows far = PlaceRowsOf(under, {0, -12, 0});
	CHECK(far.Up().y == -1.0f);
	CHECK(std::abs(far.Head[1].w - 12.0f) < 0.01f);
	CHECK(far.SunHere().r == 0.0f);
}

TEST_CASE("the Atmosphere of a world says what the air round its planets is like", "[render][planet]") {
	const scene::TerrainPlanet planet{.Radius = 1'000'000.0f};
	const AirNumbers usual = AirNumbersOf({}, planet);
	scene::Environment environment;
	environment.HasAtmosphere = environment.HasAtmosphereCompute = true;
	CHECK(AirNumbersOf(environment, planet) == usual);

	scene::Environment own = environment;
	own.AirCompute.Height *= 2.0f;
	const AirNumbers tall = AirNumbersOf(own, planet);
	CHECK(std::abs(tall.Top / usual.Top - 2.0) < 1e-9);
	CHECK(tall.Gas == usual.Gas);

	// A bigger planet for the same body: less high air, and as much over a head.
	own = environment;
	own.AirCompute.PlanetRadius *= 4.0f;
	const AirNumbers low = AirNumbersOf(own, planet);
	CHECK(std::abs(low.Top / usual.Top - 0.5) < 1e-6);
	CHECK(std::abs(low.Gas.b * low.Thins.x / (usual.Gas.b * usual.Thins.x) - 1.0) < 1e-6);

	own = environment;
	own.AirCompute.Samples = 24;
	scene::WorldLighting lighting = Lit(1'000'000.0f);
	lighting.EnvironmentState.HasAtmosphere = lighting.EnvironmentState.HasAtmosphereCompute = true;
	lighting.EnvironmentState.AirCompute.Samples = 24;
	CHECK(PlaceRowsOf(lighting, {0, 2, 0}).Head[5].w == 24.0f);

	own = environment;
	own.Air.Density = 0.0f;
	CHECK(AirNumbersOf(own, planet).Gas == glm::dvec3(0.0));
	own = environment;
	own.Air.Haze = 4.0f;
	CHECK(AirNumbersOf(own, planet).Haze.g > 4.0 * usual.Haze.g);
	own = environment;
	own.AirCompute.Enabled = false;
	CHECK(AirNumbersOf(own, planet).Top == 0.0);
	own = environment;
	own.AirCompute.Shader = scene::AtmosphereProceduralShader::Mars;
	const AirNumbers dust = AirNumbersOf(own, planet);
	CHECK(dust.Haze.r > dust.Haze.b);
	CHECK(dust.Gas.b < 0.1 * usual.Gas.b);
}

TEST_CASE("layers of round ground are told how high and how level it lies anywhere", "[render][planet]") {
	scene::PlanetSet planets;
	planets.Count = 1;
	planets.Bodies[0].Middle = {0.0, -1'000'000.0, 0.0};
	planets.Bodies[0].Planet = {.Radius = 1'000'000.0f};
	const auto land = scene::PlanetGround::Make(planets.Bodies[0].Planet, nullptr);
	const auto round = scene::RoundGround::Make(planets, {&land, 1});
	// A way past the horizon meets no ground before the lowest that is drawn.
	const PlaceRows drawn = PlaceRowsOf(Lit(1'000'000.0f), {0, 2, 0}, round.get());
	CHECK(drawn.Head[7].w == float(round->Bodies()[0].Radius - round->Bodies()[0].Inner));
	CHECK(drawn.Head[7].w > 0.0f);
	CHECK(PlaceRowsOf(Lit(1'000'000.0f), {0, 2, 0}).Head[7].w == 0.0f);
	const scene::TerrainLayer layer{.Index = 0};
	const std::array<double, 3> far{0.0, -2'000'750.0, 0.0}, flank{1'000'040.0, -1'000'000.0, 0.0};
	const TerrainRulesUniforms under = TerrainRulesFor({&layer, 1}, far, round.get());
	CHECK(under.Anchor.y == 750.0f);
	CHECK(glm::vec3(under.Round) == glm::vec3(0, -1, 0));
	CHECK(under.Round.w == 1'000'750.0f);
	const TerrainRulesUniforms beside = TerrainRulesFor({&layer, 1}, flank, round.get());
	CHECK(beside.Anchor.y == 40.0f);
	CHECK(glm::vec3(beside.Round) == glm::vec3(1, 0, 0));
	// Flat ground is as it was: heights over the world's zero, and nothing round.
	const TerrainRulesUniforms flat = TerrainRulesFor({&layer, 1}, {5.0, 12.0, 7.0});
	CHECK(flat.Anchor.y == 12.0f);
	CHECK(flat.Round == glm::vec4(0.0f));
}
