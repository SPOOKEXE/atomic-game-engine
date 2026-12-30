// The biomes of a round body by name: shares that add up, borders that are none, the same bits
// everywhere, and the faces that squares of its ground are named by.

#include <engine/scene/planets/PlanetBiomes.hpp>
#include <engine/scene/planets/PlanetFaces.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <random>
#include <set>
#include <string_view>

using namespace engine;
using namespace engine::scene;

TEST_SUITE_ID("engine.scene.planetbiomes");
TEST_DEPENDS("engine.scene.planetground");
TEST_TIER("fast");

namespace {
	PlanetPlace Unit(const PlanetPlace &a) {
		const double length = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
		return {a[0] / length, a[1] / length, a[2] / length};
	}
	PlanetPlace Way(std::mt19937 &random) {
		std::normal_distribution<double> spread;
		return Unit({spread(random), spread(random), spread(random)});
	}
	double Total(const PlanetBiomeShares &shares) {
		double total = 0.0;
		for (const float share : shares)
			total += share;
		return total;
	}
	double Step(const PlanetBiomeShares &a, const PlanetBiomeShares &b) {
		double most = 0.0;
		for (size_t index = 0; index < PLANET_BIOMES; ++index)
			most = std::max(most, std::abs(double(a[index]) - double(b[index])));
		return most;
	}
	std::string_view MostOf(const PlanetBiomeShares &shares) {
		return PlanetBiomeTable()[size_t(std::ranges::max_element(shares) - shares.begin())].Name;
	}
}

TEST_CASE("each climate has biomes whose shares add up to one", "[scene][planet]") {
	std::set<std::string_view> names;
	for (const PlanetBiomeWish &wish : PlanetBiomeTable()) {
		INFO(wish.Name);
		CHECK(names.insert(wish.Name).second);
		CHECK(PlanetBiomeTable()[FindPlanetBiome(wish.Name)].Name == wish.Name);
		// In the middle of its wish it is what one says one stands in.
		const auto middle = [](float low, float high, float least, float most) {
			return (std::max(low, least) + std::min(high, most)) * 0.5f;
		};
		const PlanetClimate climate{
			middle(wish.Coldest, wish.Warmest, -20.0f, 32.0f), middle(wish.Driest, wish.Wettest, 0.0f, 1.0f)
		};
		CHECK(MostOf(PlanetBiomesOf(climate, wish.OverWater > 0.0f ? 1.0f : NO_PLANET_WATER)) == wish.Name);
	}
	CHECK(FindPlanetBiome("Swamp") == PLANET_BIOMES);

	// Everywhere in the climate, past its ends too, and a small step changes them by little.
	PlanetBiomeShares before{};
	for (int warm = -150; warm <= 150; ++warm)
		for (int damp = 0; damp <= 100; ++damp)
			for (const float over : {-5.0f, 0.0f, 12.0f, 60.0f, NO_PLANET_WATER}) {
				const PlanetClimate climate{float(warm) * 0.5f, float(damp) * 0.01f};
				const PlanetBiomeShares shares = PlanetBiomesOf(climate, over);
				if (std::abs(Total(shares) - 1.0) > 0.001 || *std::ranges::min_element(shares) < 0.0f)
					FAIL("at " << climate.Temperature << " degrees, " << climate.Moisture);
				if (over == NO_PLANET_WATER) {
					if (damp > 0 && Step(before, shares) > 0.1)
						FAIL("a jump at " << climate.Temperature << " degrees, " << climate.Moisture);
					before = shares;
				}
			}

	// The same bits on each platform that is tested.
	uint64_t hash = 1;
	for (int index = 0; index < 4'000; ++index)
		for (const float share : PlanetBiomesOf(
				 {float(index % 97) * 0.61f - 21.0f, float(index % 61) / 60.0f}, float(index % 13) * 9.0f
			 ))
			hash = (hash ^ std::bit_cast<uint32_t>(share)) * 0x100000001b3ull;
	CHECK(hash == 0xe8dae9579e406c7eull);
}

TEST_CASE("the biomes of a planet go over into each other without a border", "[scene][planet]") {
	TerrainPlanet planet;
	planet.Radius = 1'000'000.0f;
	planet.Seed = 5;
	const auto ground = PlanetGround::Make(planet, nullptr);
	std::mt19937 random(11);
	std::array<double, PLANET_BIOMES> land{};
	double places = 0.0, worst = 0.0;
	for (int index = 0; index < 10'000; ++index) {
		const PlanetPlace way = Way(random), aside = Way(random);
		const double height = ground->HeightAt(way);
		const PlanetBiomeShares here = PlanetBiomesAt(*ground, way, height);
		REQUIRE(std::abs(Total(here) - 1.0) < 0.001);
		// 100 metres on, over level ground.
		const double out = way[0] * aside[0] + way[1] * aside[1] + way[2] * aside[2];
		PlanetPlace along = Unit({aside[0] - way[0] * out, aside[1] - way[1] * out, aside[2] - way[2] * out});
		for (size_t axis = 0; axis < 3; ++axis)
			along[axis] = way[axis] + along[axis] * 1.0e-4;
		worst = std::max(worst, Step(here, PlanetBiomesAt(*ground, Unit(along), height)));
		if (height < 0.0) continue;
		places += 1.0;
		for (size_t biome = 0; biome < PLANET_BIOMES; ++biome)
			land[biome] += here[biome];
	}
	CHECK(worst < 0.05);
	// A cold pole, a hot middle, and the sea under both.
	CHECK(MostOf(PlanetBiomesAt(*ground, {0.0, 1.0, 0.0}, 0.0)) == "Ice");
	CHECK(land[size_t(PlanetBiome::RainForest)] + land[size_t(PlanetBiome::Savanna)] > 0.02 * places);
	CHECK(PlanetOverWaterAt(*ground, {1.0, 0.0, 0.0}, 30.0) == 30.0f);
	planet.HasSea = false;
	CHECK(PlanetOverWaterAt(*PlanetGround::Make(planet, nullptr), {1.0, 0.0, 0.0}, 30.0) == NO_PLANET_WATER);
}

TEST_CASE(
	"a place on a face is found again, and the squares of all faces cover the ball", "[scene][planet]"
) {
	std::mt19937 random(3);
	for (int index = 0; index < 20'000; ++index) {
		const PlanetPlace way = Way(random);
		const PlanetFacePlace place = PlanetFaceAt(way);
		const PlanetPlace again = PlanetWayAt(place);
		for (size_t axis = 0; axis < 3; ++axis)
			REQUIRE(std::abs(again[axis] - way[axis]) < 1.0e-10);
	}
	CHECK(PlanetAreaAt({0, 0.5, 0.5}) == 1.0);
	// Each face is a sixth of the ball: 4 pi / 6, by squares of a quarter turn over 200.
	constexpr int SIDE = 200;
	double area = 0.0, least = 1.0;
	for (int row = 0; row < SIDE; ++row)
		for (int column = 0; column < SIDE; ++column) {
			const double part = PlanetAreaAt({3, (column + 0.5) / SIDE, (row + 0.5) / SIDE});
			area += part;
			least = std::min(least, part);
		}
	const double step = 0.5 * 3.141592653589793 / SIDE;
	CHECK(std::abs(area * step * step / (4.0 * 3.141592653589793 / 6.0) - 1.0) < 1.0e-4);
	CHECK(least > 0.7);
	// Its axes are those its places go along.
	for (uint32_t face = 0; face < PLANET_FACES; ++face) {
		const PlanetFaceAxes axes = PlanetFaceAxesOf(face);
		const PlanetPlace from = PlanetWayAt({face, 0.5, 0.5}), to = PlanetWayAt({face, 0.6, 0.5});
		double along = 0.0;
		for (size_t axis = 0; axis < 3; ++axis)
			along += (to[axis] - from[axis]) * axes.Right[axis];
		CHECK(along > 0.1);
	}
}
