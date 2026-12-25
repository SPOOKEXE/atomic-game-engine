// The shores of an ocean through the whole server step: ground found from above,
// sent, and baked to the same map by a replica that has none of it.

#include "WaterWorld.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/ShoreMap.hpp>
#include <engine/water/Shores.hpp>
#include <engine/water/WaterField.hpp>
#include <engine/water/WaterStep.hpp>
#include <engine/water/Waves.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

TEST_SUITE_ID("engine.water.shores")
TEST_DEPENDS("engine.water.shore-map")
TEST_DEPENDS("engine.water.step")

using namespace engine;
using Catch::Approx;
using water::testing::Block;
using water::testing::SendTiles;
using water::testing::TICK;
using water::testing::WaterWorld;

namespace {
	// An ocean 8 metres deep with a shore box of 96 by 80 metres about its position.
	ecs::Entity Ocean(WaterWorld &world, bool hasShore = true, core::Vector3 at = {}) {
		const ecs::Entity body = world.Store.CreateInstance(scene::WaterBodyClass(), "Ocean");
		world.Store.SetParent(body, world.Workspace);
		world.Store.Set(body, scene::Transform{core::CFrame{at}});
		auto *settings = world.Store.GetMutable<scene::WaterBody>(body);
		settings->Shape = scene::WaterShape::Ocean;
		settings->Size = {96.0f, 8.0f, 80.0f};
		settings->ShoreWaves = hasShore;
		world.Store.GetMutable<scene::WaterCells>(body)->CellSize = 1.0f;
		auto *waves = world.Store.GetMutable<scene::WaterWaves>(body);
		waves->Height = 1.0f;
		waves->Length = 24.0f;
		return body;
	}

	size_t TilesOf(const ecs::Store &store, ecs::Entity body) {
		size_t tiles = 0;
		store.EachChild(body, [&](ecs::Entity child) {
			tiles += store.Has<scene::WaterTile>(child) ? 1 : 0;
		});
		return tiles;
	}

	// Runs until the newest map of `body` is all there is, or `seconds` are over.
	bool Settle(WaterWorld &world, ecs::Entity body, float seconds) {
		for (float left = seconds; left > 0.0f; left -= 0.25f) {
			world.Run(0.25f);
			const water::ShoreView shore = water::ShoreOf(world.Store, body);
			if (shore.Map != nullptr && shore.Share >= 1.0f) return true;
		}
		return false;
	}

	// `body` as floating things find it, `seconds` into its waves.
	water::CompiledWater Compiled(WaterWorld &world, ecs::Entity body, double seconds) {
		const water::WaterField field = water::CompileWater(world.Store, seconds);
		const auto found = std::ranges::find(field.Bodies, body, &water::CompiledWater::Body);
		REQUIRE(found != field.Bodies.end());
		return *found;
	}

	// Metres the ground stands over the still water at a place in the world.
	float GroundAt(const water::ShoreView &shore, float x, float z) {
		return shore.Map->CellAt(x - shore.Corner.X, z - shore.Corner.Z).Ground;
	}
}

TEST_CASE("a replica with no ground of its own bakes the server's shore", "[water][shore]") {
	WaterWorld server, client;
	// Rock, a roof far over the water, a crate that is no ground, and earth that no
	// viewer is near.
	Block(server, {20.0f, -2.0f, 5.0f}, {16.0f, 10.0f, 20.0f});
	Block(server, {-20.0f, 14.0f, 0.0f}, {10.0f, 1.0f, 10.0f});
	server.Box({0.0f, 0.5f, -25.0f}, {3.0f, 3.0f, 3.0f}, 400.0f);
	const ecs::Entity terrain = scene::TerrainInstanceOf(server.Store);
	REQUIRE(terrain != ecs::NULL_ENTITY);
	server.Store.GetMutable<scene::SmoothTerrain>(terrain)->Smooth = true;
	REQUIRE(scene::EditTerrain(server.Store, {.Centre = {-20.0, -4.0, 0.0}, .Extent = {9.0f, 9.0f, 9.0f}}));

	const ecs::Entity body = Ocean(server), copy = Ocean(client), plain = Ocean(server, false);
	client.Store.SetAdoptOnly(true);
	for (int tick = 0; tick < 240; tick++) {
		server.Systems.Tick(server.Store, TICK);
		// One tile is late.
		SendTiles(server.Store, body, client.Store, copy, 1);
		if (const auto *sent = server.Store.Get<scene::WaterShore>(body)) client.Store.Set(copy, *sent);
		client.Systems.Tick(client.Store, TICK);
	}
	const water::ShoreView here = water::ShoreOf(server.Store, body);
	REQUIRE(here.Map != nullptr);
	CHECK(here.Share == 1.0f);
	CHECK(here.Last == nullptr);
	CHECK(GroundAt(here, 20.0f, 5.0f) == Approx(3.0f).margin(0.02f));
	CHECK(GroundAt(here, -20.0f, 0.0f) == Approx(5.0f).margin(0.15f));
	CHECK(GroundAt(here, 0.0f, -25.0f) == Approx(-8.0f).margin(0.02f));
	// Most of the box is bare floor, which needs no tile.
	CHECK(TilesOf(server.Store, body) > 4);
	CHECK(TilesOf(server.Store, body) < 20);
	CHECK(water::ShoreOf(client.Store, copy).Map == nullptr);

	SendTiles(server.Store, body, client.Store, copy);
	REQUIRE(Settle(client, copy, 5.0f));
	const water::ShoreView there = water::ShoreOf(client.Store, copy);
	CHECK(there.Map->Signature() == here.Map->Signature());
	CHECK((there.Corner == here.Corner));

	// So a thing afloat is at the same height on both, and the rock is dry inside.
	const water::CompiledWater ours = Compiled(server, body, 50.0), theirs = Compiled(client, copy, 50.0);
	int wet = 0;
	for (float x = -45.0f; x < 45.0f; x += 5.3f)
		for (float z = -37.0f; z < 37.0f; z += 4.9f) {
			const auto a = ours.At({x, 0.0f, z}), b = theirs.At({x, 0.0f, z});
			REQUIRE(a.has_value() == b.has_value());
			if (!a) continue;
			REQUIRE(a->Height == b->Height);
			REQUIRE((a->Velocity == b->Velocity));
			wet++;
		}
	CHECK(wet > 100);
	CHECK_FALSE(ours.At({20.0f, 0.0f, 5.0f}).has_value());
	CHECK(Compiled(server, plain, 50.0).At({20.0f, 0.0f, 5.0f}).has_value());

	// Without the switch there is no row, no tile and no map.
	CHECK(water::ShoreOf(server.Store, plain).Map == nullptr);
	CHECK(TilesOf(server.Store, plain) == 0);
	CHECK_FALSE(server.Store.Has<scene::WaterShore>(plain));

	// Switched off, all of it goes.
	server.Store.GetMutable<scene::WaterBody>(body)->ShoreWaves = false;
	server.Run(0.1f);
	CHECK(water::ShoreOf(server.Store, body).Map == nullptr);
	CHECK(TilesOf(server.Store, body) == 0);
	CHECK_FALSE(server.Store.Has<scene::WaterShore>(body));
}

TEST_CASE(
	"a shore follows its ground, its sea and its level, and a saved one goes on the same", "[water][shore]"
) {
	WaterWorld world;
	const ecs::Entity rock = Block(world, {10.0f, -3.0f, 0.0f}, {20.0f, 8.0f, 20.0f});
	const ecs::Entity body = Ocean(world, true, {0.0f, 0.0f, 0.0f});
	const ecs::Entity crate = world.Box({-10.0f, 0.0f, 24.0f}, {0.5f, 0.5f, 0.5f}, 500.0f);
	REQUIRE(Settle(world, body, 10.0f));
	const auto first = water::ShoreOf(world.Store, body).Map;

	// A centimetre of sand, found when the ground is looked at again, makes no new map.
	const ecs::Entity pebble = Block(world, {-20.5f, -7.995f, 0.5f}, {0.4f, 0.01f, 0.4f});
	world.Run(8.0f);
	CHECK(water::ShoreOf(world.Store, body).Map == first);
	world.Store.DestroyInstance(pebble);

	// Another rock does, and it takes over slowly.
	Block(world, {-25.0f, -3.0f, 10.0f}, {12.0f, 8.0f, 12.0f});
	water::ShoreView shore;
	for (int tick = 0; tick < 1200 && shore.Last == nullptr; tick++) {
		world.Run(TICK);
		shore = water::ShoreOf(world.Store, body);
	}
	REQUIRE(shore.Last == first);
	CHECK(shore.Share < 0.05f);
	CHECK(GroundAt(shore, -25.0f, 10.0f) == Approx(1.0f).margin(0.02f));

	// Saved in the middle of that, and in the middle of the next bake.
	const auto goesOn = [&] {
		core::ByteWriter writer;
		world.Store.Save(writer);
		WaterWorld loaded;
		core::ByteReader reader(writer.Bytes());
		REQUIRE(loaded.Store.Load(reader));
		for (int tick = 0; tick < 300; tick++) {
			world.Run(TICK);
			loaded.Run(TICK);
			const water::ShoreView a = water::ShoreOf(world.Store, body),
								   b = water::ShoreOf(loaded.Store, body);
			REQUIRE(b.Map != nullptr);
			REQUIRE(a.Share == b.Share);
			REQUIRE((a.Last == nullptr) == (b.Last == nullptr));
			// What floats rides through the change of maps.
			REQUIRE(std::fabs(world.MotionOf(crate).Linear.Y) < 3.0f);
			REQUIRE(std::fabs(world.At(crate).Y) < 1.5f);
		}
		const water::ShoreView a = water::ShoreOf(world.Store, body), b = water::ShoreOf(loaded.Store, body);
		CHECK(a.Map->Signature() == b.Map->Signature());
	};
	world.Run(1.0f);
	CHECK(water::ShoreOf(world.Store, body).Share < 1.0f);
	goesOn();
	REQUIRE(Settle(world, body, 10.0f));

	const auto second = water::ShoreOf(world.Store, body).Map;
	world.Store.GetMutable<scene::WaterWaves>(body)->Direction = 120.0f;
	world.Run(0.1f);
	CHECK(water::ShoreOf(world.Store, body).Map == second);
	goesOn();
	REQUIRE(Settle(world, body, 10.0f));
	const auto turned = water::ShoreOf(world.Store, body).Map;
	CHECK(turned->Sea.Direction == 120.0f);

	// A tide of centimetres is not worth a map, and one of half a metre is.
	world.Store.GetMutable<scene::WaterBody>(body)->Level = 0.02f;
	world.Run(2.0f);
	CHECK(water::ShoreOf(world.Store, body).Map == turned);
	world.Store.GetMutable<scene::WaterBody>(body)->Level = 0.5f;
	world.Run(2.0f);
	REQUIRE(Settle(world, body, 10.0f));
	CHECK(GroundAt(water::ShoreOf(world.Store, body), 10.0f, 0.0f) == Approx(0.5f).margin(0.02f));

	// Another box begins again, and a sunk rock is gone from the ground.
	world.Store.DestroyInstance(rock);
	world.Store.GetMutable<scene::WaterBody>(body)->Size = {64.0f, 8.0f, 64.0f};
	world.Run(TICK);
	CHECK(water::ShoreOf(world.Store, body).Map == nullptr);
	REQUIRE(Settle(world, body, 10.0f));
	CHECK(GroundAt(water::ShoreOf(world.Store, body), 10.0f, 0.0f) == Approx(-8.5f).margin(0.02f));
}

TEST_CASE("a shore has the same map at the same tick with any number of workers", "[water][shore]") {
	constexpr int MOST_TICKS = 240;
	std::shared_ptr<const water::ShoreMap> alone;
	int tick = 0;
	for (const unsigned workers : {0u, 1u, 8u}) {
		parallel::Jobs::Stop();
		if (workers > 0) parallel::Jobs::Start(workers);
		parallel::SetForceSerialCompute(workers == 0);
		WaterWorld world;
		Block(world, {10.0f, -3.0f, 0.0f}, {20.0f, 8.0f, 20.0f});
		const ecs::Entity body = Ocean(world);
		// Its four headings are baked apart where there are workers for it.
		auto *waves = world.Store.GetMutable<scene::WaterWaves>(body);
		waves->Model = scene::WaterWaveModel::WindSea;
		waves->WindSpeed = 9.0f;
		int ticks = 0;
		while (water::ShoreOf(world.Store, body).Map == nullptr && ticks < MOST_TICKS) {
			world.Run(TICK);
			ticks++;
		}
		const auto map = water::ShoreOf(world.Store, body).Map;
		REQUIRE(map != nullptr);
		if (alone == nullptr) {
			alone = map;
			tick = ticks;
		}
		CHECK(ticks == tick);
		CHECK(map->Signature() == alone->Signature());
	}
	parallel::SetForceSerialCompute(false);
	parallel::Jobs::Stop();
	parallel::Jobs::Start();

	// And it is the one a plain bake of that rock gives.
	water::ShoreGround ground{96, 80, 1.0f, 8.0f, {}};
	for (int32_t z = 0; z < 80; z++)
		for (int32_t x = 0; x < 96; x++) {
			const bool isRock = x >= 48 && x < 68 && z >= 30 && z < 50;
			ground.Steps.push_back(
				static_cast<uint16_t>(isRock ? 9.0f / scene::WATER_TILE_STEP + 0.5f : 0.0f)
			);
		}
	water::ShoreBake bake(ground, alone->Sea);
	REQUIRE(bake.Step(bake.Rows()));
	CHECK(bake.Map()->Signature() == alone->Signature());
}

TEST_CASE("a change of the sea during a bake begins it anew, and only once", "[water][shore]") {
	parallel::Jobs::Start();
	WaterWorld world;
	Block(world, {10.0f, -3.0f, 0.0f}, {20.0f, 8.0f, 20.0f});
	const ecs::Entity body = Ocean(world);
	// So fine a grid that a bake takes many ticks.
	world.Store.GetMutable<scene::WaterCells>(body)->CellSize = 0.4f;
	const auto turn = [&](float direction) {
		world.Store.GetMutable<scene::WaterWaves>(body)->Direction = direction;
	};
	const auto untilNew = [&](const std::shared_ptr<const water::ShoreMap> &old, const auto &each) {
		int ticks = 0;
		while (water::ShoreOf(world.Store, body).Map == old && ticks < 600) {
			each(ticks);
			world.Run(TICK);
			ticks++;
		}
		return ticks;
	};
	REQUIRE(Settle(world, body, 10.0f));
	const auto first = water::ShoreOf(world.Store, body).Map;
	turn(20.0f);
	const int whole = untilNew(first, [](int) {});
	REQUIRE(whole > 20);
	REQUIRE(Settle(world, body, 10.0f));

	// Half way there it is dropped, and nobody sees a map of the sea in between.
	const auto second = water::ShoreOf(world.Store, body).Map;
	turn(40.0f);
	const int late = untilNew(second, [&](int tick) {
		if (tick == whole / 2) turn(60.0f);
	});
	CHECK(water::ShoreOf(world.Store, body).Map->Sea.Direction == 60.0f);
	CHECK(late > whole);
	CHECK(late <= whole * 3 / 2 + 2);
	REQUIRE(Settle(world, body, 10.0f));

	// A new rock begins a bake as a new sea does, and the old map stays until that is done.
	const auto level = water::ShoreOf(world.Store, body).Map;
	Block(world, {-25.0f, -3.0f, 10.0f}, {12.0f, 8.0f, 12.0f});
	int begun = 0;
	const uint64_t tasks = parallel::ReadTaskStatistics().Started;
	(void)untilNew(level, [&](int tick) {
		if (parallel::ReadTaskStatistics().Started == tasks || begun > 0) return;
		begun = tick;
		// The old map stays while the next is made.
		CHECK(water::ShoreOf(world.Store, body).Share == 1.0f);
	});
	CHECK(begun > 0);
	// The look that was under way may have passed half of the rock. The next one has it all.
	const auto half = water::ShoreOf(world.Store, body).Map;
	if (GroundAt(water::ShoreOf(world.Store, body), -25.0f, 10.0f) < 0.9f) (void)untilNew(half, [](int) {});
	CHECK(GroundAt(water::ShoreOf(world.Store, body), -25.0f, 10.0f) == Approx(1.0f).margin(0.02f));
	REQUIRE(Settle(world, body, 10.0f));

	// A sea that never rests has a map all the same.
	const auto third = water::ShoreOf(world.Store, body).Map;
	const int restless = untilNew(third, [&](int tick) { turn(60.0f + static_cast<float>(tick + 1)); });
	CHECK(restless <= whole + 4);
}

TEST_CASE("a world that ends during a bake takes the bake with it", "[water][shore]") {
	parallel::Jobs::Start();
	{
		WaterWorld world;
		Block(world, {10.0f, -3.0f, 0.0f}, {20.0f, 8.0f, 20.0f});
		const ecs::Entity body = Ocean(world);
		world.Store.GetMutable<scene::WaterCells>(body)->CellSize = 0.2f;
		const uint64_t before = parallel::ReadTaskStatistics().Started;
		for (int tick = 0; tick < 240 && parallel::ReadTaskStatistics().Started == before; tick++)
			world.Run(TICK);
		REQUIRE(parallel::ReadTaskStatistics().Started > before);
		REQUIRE(water::ShoreOf(world.Store, body).Map == nullptr);
	}
	const parallel::TaskStatistics after = parallel::ReadTaskStatistics();
	CHECK(after.Finished == after.Started);
	CHECK(after.Ready == 0);
}

TEST_CASE("the sea of a shore map is about as high as the waves of the wind", "[water][shore]") {
	WaterWorld world;
	Block(world, {10.0f, -3.0f, 0.0f}, {20.0f, 8.0f, 20.0f});
	const ecs::Entity body = Ocean(world);
	auto *waves = world.Store.GetMutable<scene::WaterWaves>(body);
	waves->Model = scene::WaterWaveModel::WindSea;
	waves->Length = 60.0f;
	waves->Count = 16;
	waves->WindSpeed = 9.0f;
	waves->Fetch = 20.0f;
	const scene::WaterWaves wind = *waves;
	REQUIRE(Settle(world, body, 10.0f));
	const auto map = water::ShoreOf(world.Store, body).Map;
	CHECK(map->Ways.size() == static_cast<size_t>(water::SHORE_HEADINGS));

	water::WaveConditions conditions;
	conditions.Depth = 200.0f;
	const water::WaveSet sea = water::MakeWaves(wind, conditions);
	float energy = 0.0f;
	for (int32_t index = 0; index < sea.Count; index++)
		energy += sea.Waves[index].Amplitude * sea.Waves[index].Amplitude * 0.5f;
	INFO("the sea has " << 4.0f * std::sqrt(energy) << " m and the map " << map->Sea.Height << " m");
	CHECK(map->Sea.Height == Approx(4.0f * std::sqrt(energy)).epsilon(0.35f));

	// Wind that turns or rises moves no map, and a calm keeps the one there is.
	world.Store.GetMutable<scene::WaterWaves>(body)->Direction = -100.0f;
	world.Run(2.0f);
	CHECK(water::ShoreOf(world.Store, body).Map == map);
	world.Store.GetMutable<scene::WaterWaves>(body)->Model = scene::WaterWaveModel::Calm;
	world.Run(2.0f);
	CHECK(water::ShoreOf(world.Store, body).Map == map);
}

TEST_CASE("a shore made of junk is bounded or refused", "[water][shore]") {
	const float bad = std::numeric_limits<float>::quiet_NaN(), huge = std::numeric_limits<float>::max();
	WaterWorld junk;
	Block(junk, {0.0f, 0.0f, 0.0f}, {4.0f, 4.0f, 4.0f});
	std::vector<ecs::Entity> oceans;
	for (int index = 0; index < 6; index++) {
		const ecs::Entity body = Ocean(junk);
		oceans.push_back(body);
		auto *cells = junk.Store.GetMutable<scene::WaterCells>(body);
		cells->CellSize = index % 2 == 0 ? bad : -huge;
		cells->Headroom = index % 2 == 0 ? huge : bad;
		if (index == 0) junk.Store.GetMutable<scene::WaterBody>(body)->Size = {bad, 1.0f, 1.0f};
		if (index == 1) junk.Store.GetMutable<scene::WaterBody>(body)->Size = {2.0f, huge, -huge};
		if (index == 2) junk.Store.GetMutable<scene::WaterWaves>(body)->Length = bad;
	}
	junk.Run(3.0f);
	CHECK(TilesOf(junk.Store, oceans[0]) == 0);
	CHECK(TilesOf(junk.Store, oceans[1]) > 0);
	CHECK(water::ShoreOf(junk.Store, oceans[2]).Map == nullptr);
	// Two is the most a world keeps.
	CHECK(TilesOf(junk.Store, oceans[3]) == 0);

	// A file that ends early, or whose grid is too wide.
	WaterWorld world;
	Block(world, {10.0f, -3.0f, 0.0f}, {20.0f, 8.0f, 20.0f});
	(void)Ocean(world);
	world.Run(0.5f);
	core::ByteWriter writer;
	world.Store.Save(writer);
	const auto bytes = writer.Bytes();
	for (const size_t part : {bytes.size() / 3, bytes.size() / 2, bytes.size() - 9}) {
		core::ByteReader reader(bytes.first(part));
		WaterWorld refused;
		CHECK_FALSE(refused.Store.Load(reader));
	}
}
