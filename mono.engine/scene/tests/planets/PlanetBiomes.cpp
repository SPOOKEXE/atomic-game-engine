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

TEST_CASE("the biomes of water go over into those of the land all the way round a lake", "[scene][planet]") {
	// Level land with lakes of one cell to some dozen, a cell as wide as on the largest planet we ship.
	constexpr uint32_t SIDE = 512;
	constexpr uint16_t LAND = 30'000, LEVEL = 29'900, BED = 29'000;
	PlanetMapAbout about;
	about.Side = SIDE, about.Radius = 250'000.0f, about.Lowest = -1'000.0f, about.Highest = 1'500.0f;
	std::vector<PlanetCell> cells(
		size_t(PlanetMap::FACES) * SIDE * SIDE,
		PlanetCell{.Height = LAND, .Moisture = 120, .Way = PlanetCell::NOWHERE}
	);
	std::mt19937 random(23);
	std::vector<uint32_t> wet;
	for (uint32_t lake = 0; lake < 1'500; ++lake) {
		auto cell = uint32_t(random() % cells.size());
		for (uint32_t more = random() % 40; cell != PlanetMap::NO_CELL; --more) {
			cells[cell].Height = BED, cells[cell].Water = LEVEL;
			wet.push_back(cell);
			if (more == 0) break;
			cell = PlanetMap::Beside(SIDE, cell, random() % 4);
		}
	}
	for (const uint32_t cell : wet)
		for (uint32_t way = 0; way < 8; ++way)
			if (const uint32_t beside = PlanetMap::Beside(SIDE, cell, way); beside != PlanetMap::NO_CELL)
				cells[beside].Water = LEVEL;
	TerrainPlanet planet;
	planet.Radius = about.Radius, planet.Seed = 3, planet.HasSea = false;
	const auto map = PlanetMap::Make(about, cells);
	REQUIRE(map != nullptr);
	const auto ground = PlanetGround::Make(planet, map);

	const auto lakeside = [](const PlanetBiomeShares &shares) {
		return double(shares[size_t(PlanetBiome::Wetland)] + shares[size_t(PlanetBiome::TropicalShore)]);
	};
	std::vector<double> steps;
	double shore = 0.0, shores = 0.0, open = 0.0;
	for (int index = 0; index < 30'000; ++index) {
		const PlanetPlace middle = map->WayOf(wet[random() % wet.size()]), off = Way(random);
		const double far = 3'000.0 * double(random() % 1'000) / 1'000.0 / double(about.Radius);
		const PlanetPlace way =
			Unit({middle[0] + off[0] * far, middle[1] + off[1] * far, middle[2] + off[2] * far});
		const double height = ground->HeightAt(way);
		const PlanetSite site = PlanetSiteAt(*ground, way, height);
		// One look says what each of the others does.
		const PlanetClimate climate = ground->ClimateAt(way, height);
		const PlanetMapPlace whole = map->At(way), soil = map->SoilAt(way);
		REQUIRE(site.Climate.Temperature == climate.Temperature);
		REQUIRE(site.Climate.Moisture == climate.Moisture);
		REQUIRE(site.Climate.Rock == climate.Rock);
		REQUIRE(site.OverWater == PlanetOverWaterAt(*ground, way, height));
		REQUIRE((whole.Lake == soil.Lake && whole.Water == soil.Water && whole.Sea == soil.Sea));
		REQUIRE((whole.Moisture == soil.Moisture && whole.Rock == soil.Rock));
		if (site.OverWater < 0.0f) continue;

		const PlanetBiomeShares here = PlanetBiomesAt(*ground, way, height);
		REQUIRE(here == PlanetBiomesOf(site.Climate, site.FromWater));
		const PlanetPlace aside = Way(random);
		const double out = way[0] * aside[0] + way[1] * aside[1] + way[2] * aside[2];
		PlanetPlace along = Unit({aside[0] - way[0] * out, aside[1] - way[1] * out, aside[2] - way[2] * out});
		for (size_t axis = 0; axis < 3; ++axis)
			along[axis] = way[axis] + along[axis] * (100.0 / double(about.Radius));
		steps.push_back(Step(here, PlanetBiomesAt(*ground, Unit(along), height)));
		const PlanetLake lake = ground->LakeAt(way);
		if (lake.Share <= 0.0)
			open = std::max(open, lakeside(here));
		else if (lake.Share > 0.45)
			shore += lakeside(here), shores += 1.0;
	}
	std::ranges::sort(steps);
	CAPTURE(steps.size(), shores, shore / shores, open, steps.back(), steps[steps.size() * 99 / 100]);
	// The share of a lake itself moves by up to a fifth over 100 metres.
	CHECK(steps[steps.size() * 99 / 100] < 0.2);
	CHECK(steps.back() < 0.4);
	CHECK(shores > 500.0);
	CHECK(shore / shores > 0.3);
	CHECK(open == 0.0);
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
