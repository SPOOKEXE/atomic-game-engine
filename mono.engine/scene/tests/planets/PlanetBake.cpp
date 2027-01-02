// The bake of a planet's map: the same from any number of workers, as much land as was asked
// for, and water that always runs down to a sea or a lake.

#include <engine/parallel/Jobs.hpp>
#include <engine/scene/planets/PlanetBake.hpp>
#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

using namespace engine;
using namespace engine::scene;

TEST_SUITE_ID("engine.scene.planetbake");
TEST_DEPENDS("engine.scene.planetmap");
TEST_TIER("fast");

namespace {
	// A small world that has had the time to fold some land.
	TerrainPlanet Planet() {
		TerrainPlanet planet;
		planet.Seed = 7, planet.Radius = 400'000.0f;
		planet.Age = 60.0f, planet.Plates = 12;
		return planet;
	}
	PlanetBakeOptions Small() {
		PlanetBakeOptions options;
		options.Side = 128, options.Samples = 4'000;
		return options;
	}

	// The level that water stands at in a cell, or that the dry ground of it has.
	double SurfaceOf(const PlanetMap &map, const PlanetCell &cell) {
		if (cell.IsSea()) return double(map.About().SeaLevel);
		return cell.IsLake() ? map.WaterOf(cell) : map.HeightOf(cell);
	}

	// Checks that all of its water ends well, and that its lakes are level and hold.
	void CheckWater(const PlanetMap &map) {
		const auto cells = map.Cells();
		const uint32_t side = map.About().Side;
		// 0 is not known yet, 1 ends in a sea or a lake, 2 is on the way being followed.
		std::vector<uint8_t> ends(cells.size(), 0);
		std::vector<uint32_t> way;
		size_t rises = 0, lost = 0, uneven = 0, leaks = 0, drowned = 0, dwindles = 0, crossings = 0;
		const auto runs = [&](uint32_t cell) {
			const uint8_t to = cells[cell].Way & 15;
			return to < 8 && !cells[cell].IsSea() ? PlanetMap::Beside(side, cell, to) : PlanetMap::NO_CELL;
		};
		const auto touch = [&](uint32_t one, uint32_t other) {
			for (uint32_t way = 0; way < 4; ++way)
				if (PlanetMap::Beside(side, one, way) == other) return true;
			return false;
		};
		for (uint32_t cell = 0; cell < cells.size(); ++cell) {
			way.clear();
			uint32_t at = cell;
			while (ends[at] == 0 && !cells[at].IsSea()) {
				ends[at] = 2, way.push_back(at);
				const uint8_t to = cells[at].Way & 15;
				if (to == PlanetCell::NOWHERE) {
					// Only a salt lake keeps its water.
					lost += cells[at].IsLake() ? 0 : 1;
					break;
				}
				const uint32_t next = PlanetMap::Beside(side, at, to);
				if (next == PlanetMap::NO_CELL || ends[next] == 2) {
					++lost;
					break;
				}
				rises += SurfaceOf(map, cells[next]) > SurfaceOf(map, cells[at]) ? 1 : 0;
				dwindles += !cells[next].IsSea() && cells[next].Flow < cells[at].Flow ? 1 : 0;
				at = next;
			}
			for (const uint32_t passed : way)
				ends[passed] = 1;

			const PlanetCell &here = cells[cell];
			// Two that run slantwise over one corner, each past the other.
			if (const uint32_t to = runs(cell); to != PlanetMap::NO_CELL && !touch(cell, to))
				for (uint32_t way = 0; way < 4; ++way) {
					const uint32_t other = PlanetMap::Beside(side, cell, way), end = runs(other);
					crossings += end != PlanetMap::NO_CELL && touch(cell, end) && !touch(other, end) &&
										 touch(end, to) && touch(other, to)
									 ? 1
									 : 0;
				}
			if (!here.IsSea() && here.Water == PlanetCell::NO_WATER)
				drowned += map.HeightOf(here) < double(map.About().SeaLevel) ? 1 : 0;
			if (!here.IsLake()) continue;
			for (uint32_t to = 0; to < 8; ++to) {
				const uint32_t beside = PlanetMap::Beside(side, cell, to);
				if (beside == PlanetMap::NO_CELL) continue;
				uneven += cells[beside].Water != here.Water ? 1 : 0;
				leaks += !cells[beside].IsLake() && cells[beside].Height < here.Water ? 1 : 0;
			}
		}
		CAPTURE(rises, lost, uneven, leaks, drowned, dwindles, crossings);
		CHECK(rises == 0);
		CHECK(lost == 0);
		CHECK(uneven == 0);
		CHECK(leaks == 0);
		CHECK(drowned == 0);
		CHECK(dwindles == 0);
		CHECK(crossings == 0);
	}
}

TEST_CASE("one worker and many bake the same file, whose water runs to a sea or a lake", "[planetbake]") {
	const bool started = parallel::Jobs::WorkerCount() > 0;
	if (!started) parallel::Jobs::Start(6);
	PlanetBakeOptions options = Small();
	options.KeepLayers = true;
	std::vector<std::pair<PlanetBakeStep, float>> told;
	options.Progress = [&](PlanetBakeStep step, float share) { told.emplace_back(step, share); };
	PlanetBakeReport report;
	const auto map = BakePlanet(Planet(), options, &report);
	REQUIRE(map != nullptr);
	parallel::SetForceSerialCompute(true);
	const auto alone = BakePlanet(Planet(), Small());
	parallel::SetForceSerialCompute(false);
	if (!started) parallel::Jobs::Stop();
	REQUIRE(alone != nullptr);
	CHECK(alone->Signature() == map->Signature());
	CHECK(alone->Write() == map->Write());

	CheckWater(*map);
	const PlanetMapAbout &about = map->About();
	CHECK(about.Side == 128);
	CHECK(about.Radius == 400'000.0f);
	CHECK(report.Lakes > 0);
	CHECK(report.SaltLakes <= report.Lakes);
	CHECK(report.Highest > 1'000.0);
	CHECK(report.Lowest < -2'000.0);
	CHECK(report.Layers.Plate.size() == map->Cells().size());
	CHECK(report.Layers.Uplift.size() == map->Cells().size());

	// Wet and dry land, young and old, and rivers that grew.
	const auto most = [&](auto &&of) { return of(*std::ranges::max_element(map->Cells(), {}, of)); };
	const auto land = [&](auto &&is) {
		return std::ranges::count_if(map->Cells(), [&](const PlanetCell &cell) {
			return !cell.IsSea() && is(cell);
		});
	};
	CHECK(land([](const PlanetCell &cell) { return cell.Moisture < 50; }) > 500);
	CHECK(land([](const PlanetCell &cell) { return cell.Moisture > 140; }) > 500);
	CHECK(land([](const PlanetCell &cell) { return cell.Fold >> 5 >= 5; }) > 200);
	CHECK(land([](const PlanetCell &cell) { return cell.Fold >> 5 == 0; }) > 200);
	CHECK(PlanetMap::FlowOf(most([](const PlanetCell &cell) { return cell.Flow; })) > 50.0);

	// Step by step, each from its beginning to its end.
	REQUIRE(told.size() > PLANET_BAKE_STEPS);
	CHECK(told.back() == std::pair(PlanetBakeStep::Water, 1.0f));
	CHECK(std::ranges::is_sorted(told));
	for (const auto &[step, share] : told)
		CHECK((share >= 0.0f && share <= 1.0f));

	// Another seed is another world.
	TerrainPlanet other = Planet();
	other.Seed = 8;
	PlanetBakeOptions quick = Small();
	quick.Side = 64, quick.Samples = 2'000;
	CHECK(BakePlanet(other, quick)->Signature() != BakePlanet(Planet(), quick)->Signature());
}

TEST_CASE("a small map is of the same planet as a large one", "[planetbake]") {
	const bool started = parallel::Jobs::WorkerCount() > 0;
	if (!started) parallel::Jobs::Start(6);
	PlanetBakeOptions options = Small();
	const auto large = BakePlanet(Planet(), options);
	options.Side = 64;
	const auto small = BakePlanet(Planet(), options);
	if (!started) parallel::Jobs::Stop();
	REQUIRE((large != nullptr && small != nullptr));
	size_t same = 0, land = 0;
	for (size_t cell = 0; cell < small->Cells().size(); ++cell) {
		const size_t face = cell / (64 * 64), row = cell / 64 % 64, column = cell % 64;
		const bool sea = large->Cells()[(face * 128 + row * 2) * 128 + column * 2].IsSea();
		same += small->Cells()[cell].IsSea() == sea;
		land += !sea;
	}
	INFO(land);
	// Two planets of as much land agree on some six cells of ten.
	CHECK(double(same) > 0.9 * double(small->Cells().size()));
}

TEST_CASE("every planet that can be asked for is baked", "[planetbake]") {
	PlanetBakeOptions options = Small();
	options.Side = 64, options.Samples = 2'000;
	struct Asked {
		const char *What;
		TerrainPlanet Planet;
	};
	std::vector<Asked> asked;
	const auto ask = [&](const char *what, auto &&change) {
		TerrainPlanet planet = Planet();
		planet.Age = 30.0f;
		change(planet);
		asked.push_back({what, planet});
	};
	ask("little land", [](TerrainPlanet &planet) { planet.LandShare = 0.08f; });
	ask("much land", [](TerrainPlanet &planet) { planet.LandShare = 0.85f; });
	ask("no land", [](TerrainPlanet &planet) { planet.LandShare = 0.0f; });
	ask("no sea floor", [](TerrainPlanet &planet) { planet.LandShare = 1.0f; });
	ask("no sea", [](TerrainPlanet &planet) { planet.HasSea = false; });
	ask("no air", [](TerrainPlanet &planet) { planet.HasAir = planet.HasSea = false; });
	ask("two plates, newborn", [](TerrainPlanet &planet) { planet.Plates = 2, planet.Age = 0.0f; });
	ask("many plates", [](TerrainPlanet &planet) { planet.Plates = 64, planet.Age = 100.0f; });
	ask("a frozen asteroid", [](TerrainPlanet &planet) {
		planet.Radius = 250.0f, planet.Temperature = -80.0f, planet.LandShare = 0.5f;
	});
	ask("a scorched giant with a high sea", [](TerrainPlanet &planet) {
		planet.Radius = 10'000'000.0f, planet.Temperature = 90.0f, planet.SeaLevel = 1'500.0f;
	});
	for (const Asked &row : asked) {
		CAPTURE(row.What);
		PlanetBakeReport report;
		const auto map = BakePlanet(row.Planet, options, &report);
		REQUIRE(map != nullptr);
		const float land = row.Planet.LandShare;
		CHECK(std::abs(report.LandShare - double(land)) < (land > 0.99f || land < 0.01f ? 0.021 : 0.02));
		const PlanetMapAbout &about = map->About();
		const float most = row.Planet.Radius * PLANET_RELIEF_SHARE;
		CHECK(about.Highest <= most);
		CHECK(about.Lowest >= -most);
		const auto sea = std::ranges::count_if(map->Cells(), &PlanetCell::IsSea);
		const auto water = std::ranges::count_if(map->Cells(), [](const PlanetCell &cell) {
			return cell.Water != PlanetCell::NO_WATER || cell.Flow != 0;
		});
		if (row.Planet.HasSea) {
			// Even where all is to be land, or its water would have nowhere to go.
			CHECK(sea > 0);
			CheckWater(*map);
		} else
			CHECK(water == 0);
		// It is a map that others can read, and land that can be stood on.
		std::string why;
		const auto read = PlanetMap::Read(map->Write(), &why);
		INFO(why);
		REQUIRE(read != nullptr);
		CHECK(read->Signature() == map->Signature());
		const auto ground = PlanetGround::Make(row.Planet, map);
		CHECK(std::isfinite(ground->HeightAt({0.6, 0.0, 0.8})));
	}
}

TEST_CASE("a bake ends soon when it is told to", "[planetbake]") {
	// At each step once, and before it has begun.
	for (size_t at = 0; at <= PLANET_BAKE_STEPS; ++at) {
		std::atomic<bool> stop = at == PLANET_BAKE_STEPS;
		size_t after = 0;
		PlanetBakeOptions options = Small();
		options.Side = 64, options.Samples = 2'000, options.Stop = &stop;
		options.Progress = [&](PlanetBakeStep step, float) {
			after += stop.load() ? 1 : 0;
			if (size_t(step) == at) stop = true;
		};
		TerrainPlanet planet = Planet();
		planet.Age = 8.0f;
		CHECK(BakePlanet(planet, options) == nullptr);
		CHECK(after == 0);
	}
}
