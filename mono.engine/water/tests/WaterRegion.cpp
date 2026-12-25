// Simulated bodies through the whole server step: ground found by rays, bodies
// afloat, lakes that flood, and what a replica is sent.

#include "WaterWorld.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/WaterRegion.hpp>
#include <engine/water/WaterStep.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

TEST_SUITE_ID("engine.water.region")
TEST_DEPENDS("engine.water.shallow")
TEST_DEPENDS("engine.water.step")

using namespace engine;
using Catch::Approx;
using water::testing::Block;
using water::testing::Calm;
using water::testing::SendTiles;
using water::testing::TICK;
using water::testing::WaterWorld;

namespace {
	// A simulated box 20 by 12 metres and 4 deep about the origin.
	ecs::Entity Region(WaterWorld &world, bool filled, bool open) {
		const ecs::Entity body = world.Store.CreateInstance(scene::WaterBodyClass(), "Region");
		world.Store.SetParent(body, world.Workspace);
		auto *settings = world.Store.GetMutable<scene::WaterBody>(body);
		settings->Shape = scene::WaterShape::Simulated;
		settings->Size = {20.0f, 4.0f, 12.0f};
		auto *cells = world.Store.GetMutable<scene::WaterCells>(body);
		cells->CellSize = 0.5f;
		cells->Filled = filled;
		cells->OpenEdges = open;
		cells->Calming = 0.6f;
		return body;
	}

	ecs::Entity Spring(WaterWorld &world, core::Vector3 place, float rate) {
		const ecs::Entity source = world.Store.CreateInstance(scene::WaterSourceClass(), "Spring");
		world.Store.SetParent(source, world.Workspace);
		world.Store.Set(source, scene::Transform{core::CFrame{place}});
		scene::WaterSource settings;
		settings.Rate = rate;
		world.Store.Set(source, settings);
		return source;
	}
}

TEST_CASE("a box floats in a simulated pool and the pool comes to rest", "[water][region]") {
	WaterWorld world;
	Block(world, {0.0f, -2.5f, 0.0f}, {40.0f, 1.0f, 40.0f});
	// An island that stands out of the pool.
	Block(world, {-6.0f, -1.0f, 0.0f}, {2.0f, 3.0f, 2.0f});
	const ecs::Entity body = Region(world, true, false);
	world.Store.GetMutable<scene::WaterCells>(body)->Calming = 3.0f;
	const ecs::Entity box = world.Box({4.0f, 1.0f, 0.0f}, {0.5f, 0.5f, 0.5f}, 500.0f);
	world.Run(0.5f);
	const auto region = water::RegionOf(world.Store, body);
	REQUIRE(region != nullptr);
	const auto island = water::CurrentWater(world.Store).At({-6.0f, 0.0f, 0.0f});
	CHECK(!island);
	const auto pool = water::CurrentWater(world.Store).At({6.0f, 0.0f, 3.0f});
	REQUIRE(pool);
	CHECK(pool->Body == body);
	CHECK(pool->Depth == Approx(2.0f).margin(0.1));
	const double held = region->Grid.Volume();
	// Two metres over all but the walls and the island.
	CHECK(held == Approx(2.0 * (19.0 * 11.0 - 4.0)).epsilon(0.01));

	float fastest = 0.0f;
	for (int tick = 0; tick < 90; tick++) {
		world.Systems.Tick(world.Store, TICK);
		for (const float speed : region->Grid.SpeedX)
			fastest = std::max(fastest, std::fabs(speed));
	}
	// The box makes waves as it lands, and none of the water goes anywhere.
	CHECK(fastest > 0.05f);
	CHECK(region->Grid.Volume() == Approx(held).epsilon(1.0e-6));
	world.Run(9.0f);
	CHECK(world.At(box).Y == Approx(0.0f).margin(0.02));
	CHECK(std::fabs(world.At(box).X - 4.0f) < 0.5f);
	CHECK(region->StillTicks >= 60);
	CHECK(region->Grid.Volume() == Approx(held).epsilon(1.0e-6));

	// Asleep, and nothing is stepped until something stirs.
	const std::vector<float> before = region->Grid.Water;
	world.Run(1.0f);
	CHECK((region->Grid.Water == before));
	world.Box({0.0f, 1.0f, 2.0f}, {0.5f, 0.5f, 0.5f}, 500.0f);
	world.Run(1.0f);
	CHECK((region->Grid.Water != before));
}

TEST_CASE("a raft of loose crates lies as still as one", "[water][region]") {
	WaterWorld world;
	Block(world, {0.0f, -2.5f, 0.0f}, {40.0f, 1.0f, 40.0f});
	(void)Region(world, true, false);
	world.Run(0.5f);
	// Over a quarter of the pool. The waves of each would drive the others for ever, if the
	// water under a crate were not slowed.
	std::vector<ecs::Entity> crates;
	for (int crate = 0; crate < 40; crate++)
		crates.push_back(world.Box(
			{2.0f + static_cast<float>(crate % 7) * 1.05f,
			 0.6f,
			 -3.0f + static_cast<float>(crate / 7) * 1.05f},
			{0.5f, 0.5f, 0.5f},
			400.0f
		));
	world.Run(12.0f);
	float quickest = 0.0f;
	for (const ecs::Entity crate : crates) {
		quickest = std::max(quickest, world.MotionOf(crate).Linear.Magnitude());
		CHECK(std::fabs(world.At(crate).Y) < 1.2f);
	}
	INFO("quickest crate " << quickest << " m/s");
	// Without that it is a quarter of a metre a second.
	CHECK(quickest < 0.1f);
}

TEST_CASE("a spring floods low ground, a wall holds it and an open edge lets it go", "[water][region]") {
	WaterWorld world;
	Block(world, {0.0f, -2.5f, 0.0f}, {40.0f, 1.0f, 40.0f});
	const ecs::Entity wall = Block(world, {0.0f, -1.5f, 0.0f}, {1.0f, 1.0f, 30.0f});
	const ecs::Entity body = Region(world, false, false);
	Spring(world, {-5.0f, -1.0f, 0.0f}, 5.0f);
	world.Run(8.0f);
	const auto region = water::RegionOf(world.Store, body);
	REQUIRE(region != nullptr);
	CHECK(region->Grid.Volume() == Approx(40.0).epsilon(0.02));
	const auto &grid = region->Grid;
	CHECK(grid.Water[grid.Index(8, 12)] > 0.3f);
	CHECK(grid.Water[grid.Index(32, 12)] == 0.0f);
	// Over the wall it goes.
	world.Run(26.0f);
	CHECK(grid.Water[grid.Index(32, 12)] > 0.1f);
	const auto below = water::CurrentWater(world.Store).At({6.0f, 0.0f, 0.0f});
	REQUIRE(below);
	CHECK(below->Height < -1.0f);
	// And through where it stood, once the ground has been looked at again.
	world.Store.DestroyInstance(wall);
	world.Run(10.0f);
	CHECK(std::fabs(grid.Water[grid.Index(8, 12)] - grid.Water[grid.Index(32, 12)]) < 0.15f);
	const double full = grid.Volume();
	world.Store.GetMutable<scene::WaterCells>(body)->OpenEdges = true;
	world.Run(8.0f);
	CHECK(grid.Volume() < 0.5 * full);
}

TEST_CASE("a lake that rises floods its shore and is owed the water", "[water][region]") {
	WaterWorld world;
	// Ground half a metre over the lake at rest, and the lake to the left of it.
	Block(world, {6.0f, -2.5f, 0.0f}, {12.0f, 6.0f, 40.0f});
	const ecs::Entity lake = world.Lake({20.0f, 3.0f, 30.0f}, Calm());
	world.Store.Set(lake, scene::Transform{core::CFrame{core::Vector3{-10.0f, 0.0f, 0.0f}}});
	scene::WaterBalance balance;
	balance.Dynamic = true;
	balance.OverflowLevel = 5.0f;
	world.Store.Set(lake, balance);
	const ecs::Entity body = Region(world, false, false);
	world.Run(3.0f);
	const auto region = water::RegionOf(world.Store, body);
	REQUIRE(region != nullptr);
	CHECK(region->Grid.Volume() == 0.0);
	// The lake's own cells are the lake's to answer for.
	const auto over = water::CurrentWater(world.Store).At({-5.0f, 0.0f, 0.0f});
	REQUIRE(over);
	CHECK(over->Body == lake);

	world.Store.GetMutable<scene::WaterBody>(lake)->Level = 0.8f;
	world.Run(40.0f);
	const float level = world.Store.Get<scene::WaterBody>(lake)->Level;
	const double pending = world.Store.Get<scene::WaterLedger>(lake)->PendingMetres;
	const double shore = region->Grid.Volume();
	INFO("shore " << shore << " m3, level " << level);
	CHECK(shore > 5.0);
	CHECK(level < 0.8f);
	CHECK(shore == Approx((0.8 - level - pending) * 20.0 * 30.0).epsilon(0.02));
}

TEST_CASE("a replica holds what it is sent and a saved region goes on the same", "[water][region]") {
	WaterWorld server, client;
	for (WaterWorld *world : {&server, &client}) {
		Block(*world, {0.0f, -2.5f, 0.0f}, {40.0f, 1.0f, 40.0f});
		Spring(*world, {-5.0f, -1.0f, 0.0f}, 2.0f);
	}
	const ecs::Entity body = Region(server, false, false), copy = Region(client, false, false);
	client.Store.SetAdoptOnly(true);
	for (int tick = 0; tick < 600; tick++) {
		server.Systems.Tick(server.Store, TICK);
		SendTiles(server.Store, body, client.Store, copy);
		client.Systems.Tick(client.Store, TICK);
	}
	const auto sent = water::RegionOf(server.Store, body), heard = water::RegionOf(client.Store, copy);
	REQUIRE(sent != nullptr);
	REQUIRE(heard != nullptr);
	CHECK((sent->Grid.Bed == heard->Grid.Bed));
	float worst = 0.0f;
	for (size_t cell = 0; cell < sent->Grid.Water.size(); cell++)
		worst = std::max(worst, std::fabs(sent->Grid.Water[cell] - heard->Grid.Water[cell]));
	INFO("furthest apart " << worst << " m");
	CHECK(worst < 0.03f);
	CHECK(heard->Grid.Volume() > 10.0);
	CHECK(heard->WaterRevision > 1);

	core::ByteWriter writer;
	server.Store.Save(writer);
	WaterWorld loaded;
	core::ByteReader reader(writer.Bytes());
	REQUIRE(loaded.Store.Load(reader));
	const auto again = water::RegionOf(loaded.Store, body);
	REQUIRE(again != nullptr);
	CHECK((again->Grid.Water == sent->Grid.Water));
	server.Run(1.0f);
	loaded.Run(1.0f);
	CHECK((water::RegionOf(loaded.Store, body)->Grid.Water == sent->Grid.Water));

	// A region of junk is refused or bounded, and one too many is not stepped.
	WaterWorld junk;
	const float bad = std::numeric_limits<float>::quiet_NaN(), huge = std::numeric_limits<float>::max();
	std::vector<ecs::Entity> regions;
	for (int index = 0; index < 12; index++) {
		const ecs::Entity odd = Region(junk, true, index % 2 == 0);
		regions.push_back(odd);
		auto *cells = junk.Store.GetMutable<scene::WaterCells>(odd);
		// One has the finest grid there can be. Its ground takes ten ticks to look for, and
		// each step of it a third of a second in a build for debugging.
		cells->CellSize = index == 1 ? 0.01f : index % 2 == 0 ? bad : index == 3 ? -1.0f : huge;
		cells->Roughness = cells->Soak = cells->RainScale = cells->Calming = bad;
		cells->Headroom = index % 2 == 0 ? huge : bad;
		if (index > 9) junk.Store.GetMutable<scene::WaterBody>(odd)->Size = {huge, huge, huge};
		if (index == 5) junk.Store.GetMutable<scene::WaterBody>(odd)->Level = bad;
	}
	Spring(junk, {0.0f, 0.0f, 0.0f}, bad);
	Spring(junk, {0.0f, 0.0f, 0.0f}, huge);
	const ecs::Entity box = junk.Box({0.0f, 0.5f, 0.0f}, {0.5f, 0.5f, 0.5f}, 500.0f);
	junk.Run(0.25f);
	size_t stepped = 0;
	int32_t most = 0;
	for (const ecs::Entity odd : regions) {
		const auto region = water::RegionOf(junk.Store, odd);
		if (region == nullptr) continue;
		stepped++;
		most = std::max({most, region->Grid.CellsX, region->Grid.CellsZ});
		CHECK(std::ranges::all_of(region->Grid.Water, [](float depth) {
			return std::isfinite(depth) && depth >= 0.0f;
		}));
	}
	CHECK(stepped == water::MAX_WATER_REGIONS);
	CHECK(most == water::MAX_SHALLOW_CELLS);
	// No size at all is the size a region has by default.
	CHECK(water::RegionOf(junk.Store, regions[2])->Grid.CellMetres == scene::WaterCells{}.CellSize);
	CHECK(water::RegionOf(junk.Store, regions[3])->Grid.CellMetres == scene::WaterCells{}.CellSize);
	const core::Vector3 at = junk.At(box);
	CHECK((std::isfinite(at.X) && std::isfinite(at.Y) && std::isfinite(at.Z)));
}

TEST_CASE("water poured into a pool or a lake is all there", "[water][region]") {
	WaterWorld world;
	Block(world, {0.0f, -2.5f, 0.0f}, {40.0f, 1.0f, 40.0f});
	const ecs::Entity body = Region(world, false, false);
	const float junk = std::numeric_limits<float>::quiet_NaN();
	// Its ground is not known yet.
	CHECK_FALSE(water::AddWater(world.Store, body, 1.0f, {}, 1.0f));
	world.Run(0.5f);
	const auto region = water::RegionOf(world.Store, body);
	REQUIRE(region != nullptr);
	CHECK_FALSE(water::AddWater(world.Store, body, junk, {}, 1.0f));
	CHECK_FALSE(water::AddWater(world.Store, body, 1.0f, {}, -1.0f));
	CHECK_FALSE(water::AddWater(world.Store, body, 1.0f, {500.0f, 0.0f, 0.0f}, 1.0f));
	CHECK(water::AddWater(world.Store, body, 40.0f, {2.0f, 0.0f, 0.0f}, 2.0f));
	// A pour narrower than a cell still lands.
	CHECK(water::AddWater(world.Store, body, 0.5f, {-2.0f, 0.0f, 0.0f}, 0.001f));
	world.Run(5.0f);
	CHECK(region->Pours.empty());
	CHECK(region->Grid.Volume() == Approx(40.5).epsilon(0.001));
	// More than there is cannot be taken.
	CHECK(water::AddWater(world.Store, body, -500.0f, {}, 50.0f));
	world.Run(10.0f);
	CHECK(region->Grid.Volume() >= 0.0);
	CHECK(region->Grid.Volume() < 1.0);
	for (size_t pour = 0; pour < water::MAX_WATER_POURS; pour++)
		(void)water::AddWater(world.Store, body, 0.001f, {}, 1.0f);
	CHECK_FALSE(water::AddWater(world.Store, body, 0.001f, {}, 1.0f));

	const ecs::Entity lake = world.Store.CreateInstance(scene::WaterBodyClass(), "Lake");
	world.Store.SetParent(lake, world.Workspace);
	world.Store.Set(lake, scene::Transform{core::CFrame{core::Vector3{200.0f, 0.0f, 0.0f}}});
	world.Store.GetMutable<scene::WaterBody>(lake)->Size = {10.0f, 4.0f, 10.0f};
	world.Run(0.1f);
	CHECK(water::AddWater(world.Store, lake, 50.0f, {}, 1.0f));
	CHECK(world.Store.Get<scene::WaterBody>(lake)->Level == Approx(0.5f));
	world.Store.GetMutable<scene::WaterBalance>(lake)->Dynamic = true;
	CHECK(water::AddWater(world.Store, lake, 500.0f, {}, 1.0f));
	CHECK(world.Store.Get<scene::WaterBody>(lake)->Level == Approx(1.0f));
}

TEST_CASE("a saved region with a number that is none is refused, and a wild one steps", "[water][region]") {
	WaterWorld world;
	Block(world, {0.0f, -2.5f, 0.0f}, {40.0f, 1.0f, 40.0f});
	const ecs::Entity body = Region(world, true, false);
	(void)world.Box({0.0f, 0.5f, 0.0f}, {0.5f, 0.5f, 0.5f}, 500.0f);
	world.Run(1.0f);
	REQUIRE(water::AddWater(world.Store, body, 1000.0f, {1.0f, 0.0f, 1.0f}, 1.0f));
	const auto held = std::const_pointer_cast<water::WaterRegion>(water::RegionOf(world.Store, body));
	REQUIRE(held != nullptr);
	REQUIRE_FALSE(held->Floaters.empty());
	REQUIRE_FALSE(held->Pours.empty());
	held->Holders.push_back({body, 0.0f});

	const auto loads = [&](WaterWorld &into) {
		core::ByteWriter writer;
		world.Store.Save(writer);
		core::ByteReader reader(writer.Bytes());
		return into.Store.Load(reader);
	};
	const std::pair<const char *, float *> numbers[] = {
		{"bed", &held->Grid.Bed[70]},
		{"water", &held->Grid.Water[70]},
		{"speed along X", &held->Grid.SpeedX[70]},
		{"speed along Z", &held->Grid.SpeedZ[70]},
		{"held rest", &held->HeldRest[70]},
		{"corner", &held->Corner.Y},
		{"floor", &held->Floor},
		{"rain", &held->PendingRain},
		{"soak", &held->PendingSoak},
		{"age of the ground", &held->GroundAge},
		{"cell", &held->Grid.CellMetres},
		{"lift", &held->Holders[0].Lift},
		{"floater", &held->Floaters[0].Body.Volume},
		{"pour", &held->Pours[0].Left},
	};
	for (const auto &[name, number] : numbers) {
		INFO(name);
		const float kept = *number;
		for (const float bad :
			 {std::numeric_limits<float>::quiet_NaN(), -std::numeric_limits<float>::infinity()}) {
			*number = bad;
			WaterWorld refused;
			CHECK_FALSE(loads(refused));
		}
		*number = kept;
	}

	// The lake these cells belong to is gone, so nothing puts its lift right.
	const float highest = std::numeric_limits<float>::max();
	held->Holders = {{ecs::Entity{0x7fffffff}, highest}};
	held->HeldBy[90] = held->HeldBy[91] = 1;
	held->HeldRest[90] = highest;
	for (size_t cell = 60; cell < 80; cell++) {
		const float wild = highest * (cell % 2 == 0 ? 1.0f : -1.0f);
		held->Grid.Water[cell] = wild;
		held->Grid.SpeedX[cell] = held->Grid.SpeedZ[cell] = -wild;
	}
	WaterWorld loaded;
	REQUIRE(loads(loaded));
	loaded.Run(0.5f);
	const auto stepped = water::RegionOf(loaded.Store, body);
	REQUIRE(stepped != nullptr);
	CHECK(std::ranges::all_of(stepped->Grid.Water, [](float metres) { return std::isfinite(metres); }));
}
