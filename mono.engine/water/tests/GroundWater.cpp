// The rivers and ponds of smooth ground, filled: the water lies in the beds that were
// cut for it, wherever the world's zero is, and has no level of its own.

#include "WaterWorld.hpp"

#include <engine/core/Name.hpp>
#include <engine/core/Random.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/terrain/RiverNetwork.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/RiverChannels.hpp>
#include <engine/water/WaterField.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>

TEST_SUITE_ID("engine.water.ground");
TEST_DEPENDS("engine.water.field");
TEST_TIER("slow");

using namespace engine;
using core::Vector3;
using water::testing::Calm;
using water::testing::WaterWorld;

TEST_CASE("the ground's own rivers lie in their beds", "[water][field]") {
	WaterWorld world;
	ecs::Store &store = world.Store;
	const ecs::Entity body = world.Lake({}, Calm());
	store.GetMutable<scene::WaterBody>(body)->Shape = scene::WaterShape::Terrain;
	// No ground, and then ground without rivers: nothing to fill.
	CHECK(water::CompileWater(store, 0.0).Bodies.empty());
	const ecs::Entity terrain = scene::TerrainInstanceOf(store);
	{
		scene::Terrain &recipe = *store.GetMutable<scene::Terrain>(terrain);
		recipe.Generator = core::Name("Island");
		recipe.Seed = 7;
		recipe.VerticalExtent = 2400.0f;
		recipe.Enabled = true;
		store.GetMutable<scene::SmoothTerrain>(terrain)->Smooth = true;
	}
	CHECK(water::CompileWater(store, 0.0).Bodies.empty());

	store.GetMutable<scene::SmoothTerrain>(terrain)->RiverCatchment = 16.0f;
	const scene::TerrainSnapshot ground = scene::TerrainSnapshotOf(store);
	REQUIRE(ground.Rivers != nullptr);
	const scene::RiverNetwork &network = *ground.Rivers;
	const scene::TerrainField land = ground.Field();
	const water::WaterField field = water::CompileWater(store, 0.0);
	REQUIRE(field.Bodies.size() == network.Ponds().size() + 1);
	CHECK(std::ranges::all_of(field.Bodies, [&](const water::CompiledWater &water) {
		return water.OfGround && water.Body == body;
	}));
	CHECK(water::CompileWater(store, 0.0).Bodies.back().Rivers == field.Bodies.back().Rivers);

	// Places all over the water, asked of the water and of the ground.
	const auto points = network.Points();
	size_t asked = 0, dry = 0, high = 0, uneven = 0;
	float worst = 0.0f;
	for (uint32_t draw = 0; draw < 4000; draw++) {
		const auto &run = network.Stretches()[size_t(
			core::Random::Range(draw, 1, 0.0f, float(network.Stretches().size()) - 0.01f)
		)];
		const uint32_t at =
			run.First + uint32_t(core::Random::Range(draw, 2, 0.0f, float(run.Count) - 1.01f));
		const scene::RiverPoint &from = points[at], &to = points[at + 1];
		// A fall is a sheet in the air and no bed, and its pool lies partly under it. At its
		// end a stream lies in the bed of what it runs into.
		if (at + 3 >= run.First + run.Count || from.Y - to.Y > 1.0f || to.Y - points[at + 2].Y > 1.0f ||
			(at > run.First && points[at - 1].Y - from.Y > 1.0f))
			continue;
		const core::Vector3 way = Vector3{to.X - from.X, 0.0f, to.Z - from.Z}.Unit();
		const float side = core::Random::Range(draw, 3, -0.45f, 0.45f) * from.Width;
		const double x = double(from.X) - double(way.Z * side), z = double(from.Z) + double(way.X * side);
		scene::RiverShore shore;
		if (!network.ShoreAt(x, z, shore) || shore.Away > -0.05f) continue;
		++asked;
		const auto wet = field.At({float(x), shore.Surface, float(z)});
		if (!wet) {
			++dry;
			continue;
		}
		high += std::abs(wet->RestHeight - shore.Surface) > 0.05f ? 1 : 0;
		const float bed = land.Ground(land.Context, x, z);
		const float off = std::abs(wet->RestHeight - wet->Depth - bed);
		worst = std::max(worst, off);
		uneven += off > 0.1f ? 1 : 0;
	}
	INFO(
		asked << " places, " << dry << " dry, " << high << " at another height, " << uneven
			  << " over another bed, the worst by " << worst << " m"
	);
	CHECK(asked > 2000);
	// Where two streams meet, one bed is cut through the other.
	CHECK(dry <= asked / 500);
	CHECK(high <= asked / 500);
	CHECK(uneven <= asked / 200);
	size_t shelving = 0;
	for (const scene::RiverPond &pond : network.Ponds()) {
		const auto wet = field.At({pond.X, pond.Y, pond.Z});
		REQUIRE(wet);
		CHECK(std::abs(wet->RestHeight - pond.Y) < 0.05f);
		const double x = double(pond.X) + double(pond.TurnX * pond.HalfX) * 0.7,
					 z = double(pond.Z) + double(pond.TurnZ * pond.HalfX) * 0.7;
		if (const auto shallow = field.At({float(x), pond.Y, float(z)}))
			shelving +=
				std::abs(shallow->RestHeight - shallow->Depth - land.Ground(land.Context, x, z)) < 0.1f;
	}

	// But where a stream has its own bed through that side of the pond.
	CHECK(shelving >= network.Ponds().size() * 8 / 10);

	// A quiet reach in the hills, from a zero close by.
	const auto reach = std::ranges::find_if(points, [&](const scene::RiverPoint &point) {
		return point.Width > 5.0f && point.Y > 50.0f && (&point)[1].Y == point.Y && point.Speed < 0.6f;
	});
	REQUIRE(reach != points.end());
	REQUIRE(
		world::ShiftWorldOrigin(
			store,
			{int64_t(reach->X / world::DEFAULT_ORIGIN_STEP),
			 0,
			 int64_t(reach->Z / world::DEFAULT_ORIGIN_STEP)}
		)
	);
	const world::WorldPoint zero = world::WorldPointOf(store, Vector3::Zero);
	const Vector3 near{float(reach->X - zero.X), float(reach->Y - zero.Y), float(reach->Z - zero.Z)};
	const auto moved = water::CompileWater(store, 0.0).At(near);
	REQUIRE(moved);
	CHECK(std::abs(moved->RestHeight - near.Y) < 0.01f);
	CHECK(water::CompileWater(store, 0.0).Bodies.back().Rivers == field.Bodies.back().Rivers);

	// Something floats on it, and neither that nor rain moves the level of the ground's water.
	auto &balance = *store.GetMutable<scene::WaterBalance>(body);
	balance.Dynamic = true;
	balance.Inflow = 1000.0f;
	CHECK_FALSE(water::AddWater(store, body, 1000.0f, near, 1.0f));
	// A box of loose water that runs over into the ground's owes it nothing.
	const ecs::Entity spill = world.Lake({40.0f, 8.0f, 40.0f}, Calm());
	{
		scene::WaterBody &loose = *store.GetMutable<scene::WaterBody>(spill);
		loose.Shape = scene::WaterShape::Simulated;
		store.GetMutable<scene::WaterCells>(spill)->Filled = true;
		store.GetMutable<scene::Transform>(spill)->Frame.Position = near + Vector3{0.0f, 2.0f, 0.0f};
	}
	const ecs::Entity box = world.Box(near + Vector3{0.0f, 0.5f, 0.0f}, {0.3f, 0.2f, 0.3f}, 400.0f);
	world.Run(1.0f);
	CHECK(water::WetBodyOf(store, box) != nullptr);
	CHECK(store.Get<scene::WaterBody>(body)->Level == 0.0f);
	CHECK(store.Get<scene::WaterBody>(body)->Displaced == 0.0f);
	const auto *cells = store.Get<scene::WaterCells>(spill);
	REQUIRE(cells != nullptr);
	if (const auto *owed = store.Get<scene::WaterLedger>(body)) CHECK(owed->PendingMetres == 0.0);
	store.Destroy(spill);

	// The channels go with the last body that asks for them.
	store.Destroy(body);
	CHECK(water::CompileWater(store, 0.0).Bodies.empty());
	CHECK(water::WaterStateOf(store)->GroundRivers == nullptr);
}
