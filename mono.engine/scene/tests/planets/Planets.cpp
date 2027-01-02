// Round bodies: their numbers, their order, which way is up near them and how they pull.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>

using namespace engine;
using namespace engine::scene;
using Catch::Approx;

TEST_SUITE_ID("engine.scene.planets");
TEST_TIER("fast");

namespace {
	void Put(ecs::Store &store, const TerrainPlanet &planet) {
		const ecs::Entity made =
			store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")), "Planet");
		store.Set(made, planet);
		store.SetParent(made, TerrainInstanceOf(store));
	}
	TerrainPlanet Ball(float x, float radius, uint32_t seed = 1) {
		TerrainPlanet planet;
		planet.Position = {x, 0.0f, 0.0f};
		planet.Radius = radius;
		planet.Seed = seed;
		return planet;
	}
}

TEST_CASE("a world without a planet is flat", "[planets]") {
	ecs::Store store("planets");
	(void)InstallServices(store);
	const PlanetSet set = PlanetsOf(store);
	CHECK_FALSE(set.Any());
	CHECK(set.UpAt({5.0, -7.0, 2.0}) == core::Vector3::YAxis);
	CHECK(set.GravityAt({5.0, -7.0, 2.0}, {1.0f, -9.0f, 0.0f}) == core::Vector3{1.0f, -9.0f, 0.0f});
	CHECK(set.AltitudeAt({5.0, -7.0, 2.0}) == -7.0);
}

TEST_CASE("bodies pull to their middles, in one order, wherever the origin is", "[planets]") {
	ecs::Store store("planets");
	(void)InstallServices(store);
	Put(store, Ball(60'000.0f, 500.0f, 2));
	Put(store, Ball(0.0f, 1'000.0f, 1));
	PlanetSet set = PlanetsOf(store);
	REQUIRE(set.Count == 2);
	CHECK(set.Bodies[0].Planet.Seed == 1);

	CHECK(set.UpAt({0.0, 0.0, 1'500.0}) == core::Vector3{0.0f, 0.0f, 1.0f});
	CHECK(set.UpAt({59'000.0, 0.0, 0.0}) == core::Vector3{-1.0f, 0.0f, 0.0f});
	CHECK(set.AltitudeAt({0.0, -1'250.0, 0.0}) == Approx(250.0));
	// At the ground, twice as far out, and half way down.
	CHECK(set.GravityAt({0.0, 1'000.0, 0.0}, {}).Y == Approx(-9.81).margin(0.01));
	CHECK(set.GravityAt({0.0, 2'000.0, 0.0}, {}).Y == Approx(-9.81 / 4.0).margin(0.01));
	CHECK(set.GravityAt({0.0, 500.0, 0.0}, {}).Y == Approx(-9.81 / 2.0).margin(0.01));

	world::WorldOrigin origin;
	origin.Steps = {3, -2, 40};
	store.SetResource(origin);
	const PlanetSet local = LocalPlanetsOf(store);
	CHECK(local.Bodies[0].Middle == PlanetPlace{-3.0 * 1'024.0, 2.0 * 1'024.0, -40.0 * 1'024.0});

	// The most there are is a limit and not a fault.
	for (uint32_t more = 0; more < 12; ++more)
		Put(store, Ball(200'000.0f + float(more) * 10'000.0f, 300.0f, 10 + more));
	set = PlanetsOf(store);
	REQUIRE(set.Count == MAXIMUM_PLANETS);
	CHECK(set.Bodies[0].Planet.Seed == 1);
	CHECK(set.Bodies[7].Planet.Seed == 15);
}

TEST_CASE("numbers that are none or too large come into range, from a file too", "[planets]") {
	TerrainPlanet planet;
	planet.Radius = std::numeric_limits<float>::quiet_NaN();
	planet.Position.X = std::numeric_limits<float>::infinity();
	planet.Gravity = -5.0f;
	planet.Plates = 5'000;
	planet.Map = core::Name("worlds/test.planet");
	const TerrainPlanet clean = SanitizedPlanet(planet);
	CHECK(clean.Radius == TerrainPlanet{}.Radius);
	CHECK(clean.Position.X == 0.0f);
	CHECK(clean.Gravity == 0.0f);
	CHECK(clean.Plates == PLANET_PLATES[1]);
	CHECK(PlanetSignature(clean) != PlanetSignature(TerrainPlanet{}));

	TerrainPlanet small;
	small.Radius = 500.0f;
	CHECK(SanitizedPlanet(small).Relief == 500.0f * PLANET_RELIEF_SHARE);
}

TEST_CASE("a ball of noise stays between its bounds and has no seam", "[planets]") {
	const auto ground = PlanetGround::Make(Ball(0.0f, 500'000.0f, 7), nullptr);
	double lowest = 0.0, highest = 0.0;
	for (int step = 0; step < 4'000; ++step) {
		const double y = 1.0 - (step + 0.5) / 2'000.0, ring = std::sqrt(1.0 - y * y), turn = step * 2.399963;
		const PlanetPlace way{ring * std::cos(turn), y, ring * std::sin(turn)};
		const double height = ground->HeightAt(way);
		lowest = std::min(lowest, height), highest = std::max(highest, height);
		// A metre further on the ground is at most a few metres higher.
		PlanetPlace beside = way;
		beside[step % 3] += 2.0e-6;
		CHECK(std::abs(ground->HeightAt(beside) - height) < 4.0);
	}
	CHECK(highest <= ground->Highest());
	CHECK(lowest >= ground->Lowest());
	CHECK(highest > 0.3 * ground->Highest());
	CHECK(lowest < 0.3 * ground->Lowest());
	CHECK(ground->ClimateAt({0.0, 1.0, 0.0}, 0.0).Temperature < -10.0f);
	CHECK(ground->ClimateAt({1.0, 0.0, 0.0}, 0.0).Temperature > 25.0f);
}
