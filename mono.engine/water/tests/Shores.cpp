// The shores of an ocean through the whole server step: ground found from above,
// sent, and baked to the same map by a replica that has none of it.

#include "WaterWorld.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/ShoreMap.hpp>
#include <engine/water/ShoreSurface.hpp>
#include <engine/water/Shores.hpp>
#include <engine/water/WaterField.hpp>
#include <engine/water/WaterStep.hpp>
#include <engine/water/Waves.hpp>
#include <engine/world/WallClock.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <string_view>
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

	// Bakes in the ticks and not beside them, for a shore that takes its map when it is there:
	// these ticks take no time, and a worker would be a hundred of them late.
	struct BakesInTicks {
		BakesInTicks() {
			parallel::SetForceSerialCompute(true);
		}
		~BakesInTicks() {
			parallel::SetForceSerialCompute(false);
		}
	};

	// What `name` counted since the counters were last read.
	double Counted(std::string_view name) {
		double count = 0.0;
		for (const core::Counter &counter : core::Metrics::Drain())
			if (counter.Name == core::Name(name)) count += counter.Value;
		return count;
	}

	// Two kilometres of coast along X: a shelf a metre and a half deep before a bank. Behind it
	// the land goes on and has no more beach.
	void Coast(WaterWorld &world) {
		Block(world, {0.0f, -4.75f, -20.0f}, {2000.0f, 6.5f, 40.0f});
		Block(world, {0.0f, -1.0f, 150.0f}, {2000.0f, 10.0f, 300.0f});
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
	// In one process both hold one map, which is the one a bake of the sent rows alone gives.
	CHECK(there.Map == here.Map);
	water::ShoreGround sent{96, 80, 1.0f, 8.0f, std::vector<uint16_t>(size_t{96} * 80, 0)};
	server.Store.EachChild(body, [&](ecs::Entity child) {
		const auto *tile = server.Store.Get<scene::WaterTile>(child);
		if (tile == nullptr) return;
		constexpr int32_t SIDE = scene::WATER_TILE_CELLS;
		for (int32_t place = 0; place < SIDE * SIDE; place++)
			sent.Steps[static_cast<size_t>(
				(tile->TileZ * SIDE + place / SIDE) * sent.CellsX + tile->TileX * SIDE + place % SIDE
			)] = tile->Depth[place];
	});
	water::ShoreBake alone(sent, here.Map->Sea);
	REQUIRE(alone.Step(alone.Rows()));
	CHECK(alone.Map()->Signature() == here.Map->Signature());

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

TEST_CASE("terrain is looked at beside the ticks and is there at the same one", "[water][shore]") {
	constexpr int MOST_TICKS = 400;
	uint64_t signature = 0;
	int first = 0;
	for (const unsigned workers : {0u, 1u, 8u}) {
		parallel::Jobs::Stop();
		if (workers > 0) parallel::Jobs::Start(workers);
		parallel::SetForceSerialCompute(workers == 0);
		WaterWorld world, loaded;
		// A post that stands in a hill, so that rays and terrain meet over one cell.
		Block(world, {-20.0f, 0.0f, 2.0f}, {6.0f, 14.0f, 6.0f});
		const ecs::Entity terrain = scene::TerrainInstanceOf(world.Store);
		world.Store.GetMutable<scene::SmoothTerrain>(terrain)->Smooth = true;
		REQUIRE(
			scene::EditTerrain(world.Store, {.Centre = {-20.0, -4.0, 0.0}, .Extent = {9.0f, 9.0f, 9.0f}})
		);
		const ecs::Entity body = Ocean(world);
		// Twelve ticks of looking.
		world.Store.GetMutable<scene::WaterCells>(body)->CellSize = 0.4f;
		const auto untilMap = [&](WaterWorld &each) {
			int ticks = 0;
			while (water::ShoreOf(each.Store, body).Map == nullptr && ticks < MOST_TICKS) {
				each.Run(TICK);
				ticks++;
			}
			return ticks;
		};
		world.Run(6.0f * TICK);
		REQUIRE(water::ShoreOf(world.Store, body).Map == nullptr);
		core::ByteWriter writer;
		world.Store.Save(writer);
		core::ByteReader reader(writer.Bytes());
		REQUIRE(loaded.Store.Load(reader));

		const int ticks = untilMap(world);
		const water::ShoreView shore = water::ShoreOf(world.Store, body);
		REQUIRE(shore.Map != nullptr);
		CHECK(GroundAt(shore, -20.0f, 2.0f) == Approx(7.0f).margin(0.02f));
		CHECK(GroundAt(shore, -20.0f, -3.0f) > 3.0f);
		CHECK(GroundAt(shore, 30.0f, 0.0f) == Approx(-8.0f).margin(0.02f));
		if (workers == 0) {
			signature = shore.Map->Signature();
			first = ticks;
		}
		CHECK(ticks == first);
		CHECK(shore.Map->Signature() == signature);

		// One that was saved in the middle of the look finds the same. It waits for its first
		// broad phase before it goes on.
		CHECK(std::abs(untilMap(loaded) - ticks) <= 2);
		REQUIRE(water::ShoreOf(loaded.Store, body).Map != nullptr);
		CHECK(water::ShoreOf(loaded.Store, body).Map->Signature() == signature);
	}
	parallel::SetForceSerialCompute(false);
	parallel::Jobs::Stop();
	parallel::Jobs::Start();
}

TEST_CASE("a server has a shore round its players only where something asks for it", "[water][shore]") {
	WaterWorld server;
	Coast(server);
	const ecs::Entity body = Ocean(server);
	server.Store.GetMutable<scene::WaterBody>(body)->ShoreFollowsViewer = true;
	// Somebody whose place is all that is known of them.
	const ecs::Entity root = server.Store.Create(), model = server.Store.Create();
	const auto stand = [&](const core::Vector3 &place) {
		server.Store.Set(root, scene::Transform{core::CFrame{place}});
	};
	stand({0.0f, 60.0f, 200.0f});
	server.Store.Set(model, scene::Character{.Root = root, .Humanoid = {}});
	server.Store.Set(model, scene::RosterMember{});
	core::Metrics::Clear();
	server.Run(3.0f);
	stand({0.0f, 2.0f, -10.0f});
	server.Run(3.0f);
	CHECK(Counted("water.shore_looks") == 0.0);
	CHECK(water::ShoreOf(server.Store, body).Map == nullptr);

	// A crate in the surf rides the waves of the shore.
	const ecs::Entity crate = server.Box({5.0f, 0.5f, -25.0f}, {0.5f, 0.5f, 0.5f}, 500.0f);
	REQUIRE(Settle(server, body, 10.0f));
	const water::ShoreView shore = water::ShoreOf(server.Store, body);
	CHECK(water::OverShore(shore, 5.0f, -25.0f));
	CHECK(GroundAt(shore, 0.0f, -10.0f) == Approx(-1.5f).margin(0.02f));

	// Nobody is there any more, and the shore rests as it is.
	server.Store.DestroyInstance(crate);
	stand({700.0f, 2.0f, -10.0f});
	server.Run(1.0f);
	core::Metrics::Clear();
	server.Run(12.0f);
	CHECK(Counted("water.shore_looks") == 0.0);
	CHECK(water::ShoreOf(server.Store, body).Map == shore.Map);

	// A script that asks for the water has it follow again.
	(void)water::CurrentWater(server.Store);
	server.Run(4.0f);
	CHECK(water::OverShore(water::ShoreOf(server.Store, body), 700.0f, -10.0f));
}

TEST_CASE("machines that began at other moments show one sea at one server time", "[water][shore]") {
	const BakesInTicks serial;
	world::RegisterWallClockTypes();
	struct Machine {
		WaterWorld World;
		ecs::Entity Body, Camera;

		Machine() {
			Coast(World);
			Body = Ocean(World);
			World.Store.GetMutable<scene::WaterBody>(Body)->ShoreFollowsViewer = true;
			World.Store.GetMutable<scene::WaterWaves>(Body)->Seed = 7;
			Camera = World.Store.CreateInstance(ecs::Classes::Find(core::Name("Camera")), "Camera");
			World.Store.SetResource(scene::ActiveCamera{Camera});
			World.Store.SetAdoptOnly(true);
		}
		void Look(const core::Vector3 &from) {
			World.Store.SetAdoptOnly(false);
			World.Store.Set(Camera, scene::Transform{core::CFrame{from}});
			World.Store.SetAdoptOnly(true);
		}
		// Word of the server that it is at `tick`.
		void Hear(uint64_t tick) {
			World.Store.SetAdoptOnly(false);
			World.Store.SetResource(world::ServerClock{0.0, 1.0 / 60.0});
			World.Store.SetResource(world::AuthorityTick{tick, World.Store.Time().Elapsed});
			World.Store.SetAdoptOnly(true);
		}
	};
	// One has been there for long, and came to this beach from another.
	Machine early, late;
	early.Look({600.0f, 2.0f, -10.0f});
	early.Hear(90000);
	early.World.Run(25.0f);
	early.Look({3.0f, 2.0f, -10.0f});
	early.World.Run(25.0f);
	late.Look({3.0f, 2.0f, -10.0f});
	late.Hear(93000);
	late.World.Run(12.0f);
	for (Machine *each : {&early, &late}) {
		each->Hear(200000);
		each->World.Run(TICK);
	}
	CHECK(early.World.Store.Time().Tick != late.World.Store.Time().Tick);
	const water::ShoreView here = water::ShoreOf(early.World.Store, early.Body);
	const water::ShoreView there = water::ShoreOf(late.World.Store, late.Body);
	REQUIRE(here.Map != nullptr);
	REQUIRE(there.Map != nullptr);
	REQUIRE(here.Share == 1.0f);
	REQUIRE(there.Share == 1.0f);
	CHECK(here.Corner == there.Corner);
	CHECK(here.Map->Signature() == there.Map->Signature());
	const water::WaterField &ours = water::CurrentWater(early.World.Store);
	const water::WaterField &theirs = water::CurrentWater(late.World.Store);
	CHECK(ours.Seconds == Approx(theirs.Seconds).margin(1.0e-9));
	int wet = 0;
	float most = 0.0f;
	// Over the shore and far out of its box.
	for (float x = -90.0f; x < 90.0f; x += 7.1f)
		for (float z = -120.0f; z < 10.0f; z += 6.3f) {
			const auto a = ours.At({x, 0.0f, z}), b = theirs.At({x, 0.0f, z});
			REQUIRE(a.has_value() == b.has_value());
			if (!a) continue;
			most = std::max(most, std::fabs(a->Height));
			CHECK(std::fabs(a->Height - b->Height) < 1.0e-3f);
			wet++;
		}
	CHECK(wet > 200);
	CHECK(most > 0.2f);
}

TEST_CASE("a world that ends during a look or a bake takes it along", "[water][shore]") {
	parallel::Jobs::Start();
	{
		WaterWorld world;
		const ecs::Entity terrain = scene::TerrainInstanceOf(world.Store);
		world.Store.GetMutable<scene::SmoothTerrain>(terrain)->Smooth = true;
		REQUIRE(scene::EditTerrain(world.Store, {.Centre = {}, .Extent = {9.0f, 9.0f, 9.0f}}));
		(void)Ocean(world);
		const uint64_t before = parallel::ReadTaskStatistics().Started;
		for (int tick = 0; tick < 10 && parallel::ReadTaskStatistics().Started == before; tick++)
			world.Run(TICK);
		REQUIRE(parallel::ReadTaskStatistics().Started > before);
	}
	const parallel::TaskStatistics looked = parallel::ReadTaskStatistics();
	CHECK(looked.Finished == looked.Started);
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

TEST_CASE("a shore that follows a viewer is there wherever they go, without a jump", "[water][shore]") {
	const BakesInTicks serial;
	WaterWorld world;
	Coast(world);
	const ecs::Entity body = Ocean(world);
	auto *settings = world.Store.GetMutable<scene::WaterBody>(body);
	settings->ShoreFollowsViewer = true;
	settings->Size.X = 192.0f;
	const auto look = [&](float x, float z) {
		water::SetShoreOnlookers(world.Store, std::array{core::Vector3{x, 2.0f, z}});
	};
	// The world has its shore from the first tick on, and can be told who looks from then.
	world.Run(TICK);
	look(200.0f, -10.0f);
	REQUIRE(Settle(world, body, 10.0f));
	water::ShoreView shore = water::ShoreOf(world.Store, body);
	const auto middleOf = [](const water::ShoreView &view) {
		return view.Corner.X + 0.5f * static_cast<float>(view.Map->CellsX) * view.Map->CellMetres;
	};
	CHECK(std::fabs(middleOf(shore) - 200.0f) <= 16.0f);
	CHECK(GroundAt(shore, 200.0f, -10.0f) == Approx(-1.5f).margin(0.02f));
	CHECK(GroundAt(shore, 200.0f, 10.0f) == Approx(4.0f).margin(0.02f));
	// It is this machine's own.
	CHECK(TilesOf(world.Store, body) == 0);
	CHECK_FALSE(world.Store.Has<scene::WaterShore>(body));
	CHECK(world.Store.Get<scene::Transform>(body)->Frame.Position == core::Vector3{});

	// Somebody walks along the beach. The waves stand still for this, so that all that moves is
	// the box: nowhere round them may the water jump, and they are never out of the box.
	int maps = 0;
	float most = 0.0f;
	std::vector<float> before;
	for (int tick = 0; tick < 60 * 40; tick++) {
		const float x = 200.0f + 4.0f * TICK * static_cast<float>(tick);
		look(x, -10.0f);
		world.Run(TICK);
		const water::ShoreView now = water::ShoreOf(world.Store, body);
		maps += now.Map != shore.Map ? 1 : 0;
		shore = now;
		REQUIRE(water::OverShore(now, x, -10.0f));
		const water::CompiledWater sea = Compiled(world, body, 50.0);
		std::vector<float> heights;
		for (float place = 140.0f; place < 420.0f; place += 10.0f) {
			const auto sample = sea.At({place, 0.0f, -6.0f});
			heights.push_back(sample ? sample->Height : -10.0f);
		}
		for (size_t index = 0; index < before.size(); index++)
			most = std::max(most, std::fabs(heights[index] - before[index]));
		before = std::move(heights);
	}
	INFO("maps on the way: " << maps << ", the most the water moved in a tick: " << most << " m");
	CHECK(maps >= 4);
	CHECK(maps <= 11);
	CHECK(most < 0.05f);

	// The zero of the world moves: the same map at the same place in the world.
	REQUIRE(Settle(world, body, 20.0f));
	shore = water::ShoreOf(world.Store, body);
	const auto held = Compiled(world, body, 50.0).At({360.0f, 0.0f, -6.0f});
	REQUIRE(held.has_value());
	const world::WorldPoint there = world::WorldPointOf(world.Store, {360.0f, 0.0f, -6.0f});
	const world::WorldPoint cornerWas = world::WorldPointOf(world.Store, shore.Corner);
	REQUIRE(world::ShiftWorldOrigin(world.Store, {1, 0, 0}));
	const core::Vector3 local = world::LocalPositionOf(world.Store, there);
	REQUIRE(std::fabs(local.X - 360.0f) > 1.0f);
	look(local.X, local.Z);
	world.Run(TICK);
	const water::ShoreView moved = water::ShoreOf(world.Store, body);
	CHECK(moved.Map == shore.Map);
	CHECK(world::WorldPointOf(world.Store, moved.Corner).X == Approx(cornerWas.X));
	const auto same = Compiled(world, body, 50.0).At(local);
	REQUIRE(same.has_value());
	CHECK(same->Height == Approx(held->Height).margin(0.01f));

	// Inland there is no beach to bake, and the last one stays where it is.
	look(local.X, local.Z + 180.0f);
	world.Run(4.0f);
	CHECK(water::ShoreOf(world.Store, body).Map == shore.Map);

	// Far off at once: another shore within seconds.
	look(local.X - 900.0f, local.Z);
	REQUIRE_FALSE(water::OverShore(water::ShoreOf(world.Store, body), local.X - 900.0f, local.Z));
	world.Run(3.0f);
	shore = water::ShoreOf(world.Store, body);
	CHECK(water::OverShore(shore, local.X - 900.0f, local.Z));
	REQUIRE(Settle(world, body, 10.0f));
	CHECK(
		GroundAt(water::ShoreOf(world.Store, body), local.X - 900.0f, local.Z) == Approx(-1.5f).margin(0.02f)
	);

	// Without anybody who looks from outside it goes along with the players, and a saved one
	// goes on where it was.
	water::SetShoreOnlookers(world.Store, {});
	world.Run(1.0f);
	core::ByteWriter writer;
	world.Store.Save(writer);
	WaterWorld loaded;
	core::ByteReader reader(writer.Bytes());
	REQUIRE(loaded.Store.Load(reader));
	world.Run(TICK);
	loaded.Run(TICK);
	const water::ShoreView a = water::ShoreOf(world.Store, body), b = water::ShoreOf(loaded.Store, body);
	REQUIRE(b.Map != nullptr);
	CHECK(a.Map->Signature() == b.Map->Signature());
	CHECK(a.Corner == b.Corner);
}

// Each look casts a ray for every cell of the box, and a world that streams has parts come and
// go somewhere all the time.
TEST_CASE("only what stands in its box has a shore look at the ground again", "[water][shore]") {
	// Nobody waits for a worker that bakes for an onlooker, and here seconds go by in no time.
	parallel::Jobs::Stop();
	WaterWorld world;
	Block(world, {10.0f, -3.0f, 0.0f}, {20.0f, 8.0f, 20.0f});
	const ecs::Entity body = Ocean(world);
	world.Store.GetMutable<scene::WaterBody>(body)->ShoreFollowsViewer = GENERATE(false, true);
	world.Run(TICK);
	water::SetShoreOnlookers(world.Store, std::array{core::Vector3{}});
	REQUIRE(Settle(world, body, 20.0f));
	const auto looksIn = [&](float seconds, const auto &each) {
		core::Metrics::Clear();
		for (float left = seconds; left > 0.0f; left -= 0.5f) {
			each();
			world.Run(0.5f);
		}
		return Counted("water.shore_looks");
	};
	ecs::Entity passing;
	const double elsewhere = looksIn(16.0f, [&] {
		if (passing != ecs::NULL_ENTITY) world.Store.DestroyInstance(passing);
		passing = Block(world, {400.0f, -3.0f, 0.0f}, {8.0f, 8.0f, 8.0f});
	});
	CHECK(elsewhere == 0.0);
	const auto before = water::ShoreOf(world.Store, body).Map;
	Block(world, {-25.0f, -3.0f, 10.0f}, {12.0f, 8.0f, 12.0f});
	CHECK(looksIn(16.0f, [] {}) == 1.0);
	REQUIRE(Settle(world, body, 20.0f));
	CHECK(water::ShoreOf(world.Store, body).Map != before);
	CHECK(GroundAt(water::ShoreOf(world.Store, body), -25.0f, 10.0f) == Approx(1.0f).margin(0.02f));
}

TEST_CASE("a replica follows its own viewer and looks at the ground itself", "[water][shore]") {
	const BakesInTicks serial;
	WaterWorld client;
	Block(client, {500.0f, -4.75f, 0.0f}, {200.0f, 6.5f, 200.0f});
	const ecs::Entity body = Ocean(client);
	client.Store.GetMutable<scene::WaterBody>(body)->ShoreFollowsViewer = true;
	const ecs::Entity camera =
		client.Store.CreateInstance(ecs::Classes::Find(core::Name("Camera")), "Camera");
	client.Store.Set(camera, scene::Transform{core::CFrame{{500.0f, 3.0f, 0.0f}}});
	client.Store.SetResource(scene::ActiveCamera{camera});
	client.Store.SetAdoptOnly(true);
	REQUIRE(Settle(client, body, 10.0f));
	const water::ShoreView shore = water::ShoreOf(client.Store, body);
	CHECK(water::OverShore(shore, 500.0f, 0.0f));
	CHECK(GroundAt(shore, 500.0f, 0.0f) == Approx(-1.5f).margin(0.02f));
}
