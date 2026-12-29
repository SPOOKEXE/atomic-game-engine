// The rivers and ponds of smooth ground, filled: the water lies in the beds that were
// cut for it, wherever the world's zero is, and has no level of its own.

#include "WaterWorld.hpp"

#include <engine/core/Name.hpp>
#include <engine/core/Random.hpp>
#include <engine/scene/content/FittedShapes.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/terrain/RiverNetwork.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/Buoyancy.hpp>
#include <engine/water/RiverChannels.hpp>
#include <engine/water/WaterField.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <thread>

TEST_SUITE_ID("engine.water.ground");
TEST_DEPENDS("engine.water.field");
TEST_TIER("slow");

using namespace engine;
using core::Vector3;
using water::testing::Calm;
using water::testing::WaterWorld;

namespace {
	// The `Island` at a fifth of its size, whose rivers grow in a second and not in eight.
	float SmallIsland(uint64_t seed, double x, double z) {
		constexpr double SHRUNK = 5.0;
		if (!(std::abs(x) < scene::RIVER_LAND / SHRUNK && std::abs(z) < scene::RIVER_LAND / SHRUNK))
			return -1.0f;
		static const scene::TerrainHeightFunction ISLAND = scene::FindTerrainGenerator(core::Name("Island"));
		return ISLAND(seed, x * SHRUNK, z * SHRUNK);
	}
}

TEST_CASE("the ground's own rivers lie in their beds", "[water][field]") {
	WaterWorld world;
	ecs::Store &store = world.Store;
	scene::RegisterTerrainGenerator(core::Name("SmallIsland"), SmallIsland, true);
	const ecs::Entity body = world.Lake({}, Calm());
	store.GetMutable<scene::WaterBody>(body)->Shape = scene::WaterShape::Terrain;
	// No ground, and then ground without rivers: nothing to fill.
	CHECK(water::CompileWater(store, 0.0).Bodies.empty());
	const ecs::Entity terrain = scene::TerrainInstanceOf(store);
	{
		scene::Terrain &recipe = *store.GetMutable<scene::Terrain>(terrain);
		recipe.Generator = core::Name("SmallIsland");
		recipe.Seed = 7;
		recipe.VerticalExtent = 700.0f;
		recipe.Enabled = true;
		store.GetMutable<scene::SmoothTerrain>(terrain)->Smooth = true;
	}
	CHECK(water::CompileWater(store, 0.0).Bodies.empty());

	store.GetMutable<scene::SmoothTerrain>(terrain)->RiverCatchment = 1.0f;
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
	CHECK(std::ranges::equal(field.Bodies.back().Rivers->Stretches(), network.Stretches()));

	// Places all over the water, asked of the water and of the ground.
	const auto points = network.Points();
	size_t asked = 0, dry = 0, high = 0, uneven = 0;
	float worst = 0.0f;
	for (uint32_t draw = 0; draw < 2800; draw++) {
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
	CHECK(asked > 1000);
	// Where two streams meet, one bed is cut through the other.
	CHECK(dry <= asked / 500);
	CHECK(high <= asked / 500);
	CHECK(uneven <= asked / 100);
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

	// What a floating box finds with one search is what each of its cells finds alone: in
	// streams that fall, at their mouths, on ponds, and over waves. Over a bank or in the
	// bed it takes the water beside it for its own, so those are left out.
	{
		scene::WaterWaves &waves = *store.GetMutable<scene::WaterWaves>(body);
		const scene::WaterWaves calm = waves;
		waves = {.Height = 0.3f, .Length = 12.0f};
		const water::WaterField rough = water::CompileWater(store, 3.0);
		waves = calm;
		scene::Collider box;
		box.Shape = scene::ShapeKind::Box;
		std::vector<water::FloatCell> cells;
		size_t boxes = 0, far = 0, slow = 0;
		double off = 0.0;
		for (uint32_t draw = 0; draw < 1500; draw++) {
			const float size = core::Random::Range(draw, 1, 0.1f, 0.6f);
			box.Extent = {size, size * 0.6f, size};
			water::CutIntoCells(box, {}, ecs::NULL_ENTITY, cells);
			const auto aside = [&](uint32_t axis) { return core::Random::Range(draw, axis, -2.0f, 2.0f); };
			Vector3 at;
			if (draw % 3 == 0) {
				const scene::RiverPond &pond = network.Ponds()[draw % network.Ponds().size()];
				at = {pond.X + aside(2) * pond.HalfX * 0.5f, pond.Y, pond.Z + aside(3) * pond.HalfZ * 0.5f};
			} else {
				size_t index = size_t(core::Random::Range(draw, 4, 0.0f, float(points.size()) - 600.0f));
				// Every other one runs down a slope and is wide enough to float in.
				const auto runs = [&](const scene::RiverPoint &from) {
					const float drop = from.Y - (&from)[1].Y;
					return from.Width > 2.0f && drop > 0.02f * std::abs(from.X - (&from)[1].X) + 0.2f &&
						   drop < 2.0f;
				};
				for (int tries = 0; draw % 3 == 1 && tries < 500 && !runs(points[index]); tries++)
					index++;
				const scene::RiverPoint &point = points[index];
				at = {point.X + aside(2) * 0.3f, point.Y, point.Z + aside(3) * 0.3f};
			}
			const core::CFrame frame =
				core::CFrame{at} *
				core::CFrame::FromEulerAnglesXYZ(aside(5) * 0.2f, aside(6), aside(7) * 0.2f);
			const water::WetPart part = water::Submerge(rough, frame, cells);
			float volume = 0.0f, wet = 0.0f, lowest = at.Y;
			for (const water::FloatCell &cell : cells)
				lowest = std::min(lowest, frame.PointToWorldSpace(cell.Centre).Y);
			bool afloat = true;
			Vector3 speed;
			for (const water::FloatCell &cell : cells) {
				volume += cell.Volume;
				const Vector3 place = frame.PointToWorldSpace(cell.Centre);
				const auto water = rough.At(place);
				afloat = afloat && water && lowest > water->Height - water->Depth;
				if (!afloat) break;
				const float tall = std::abs(frame.RightVector().Y) * cell.HalfSize.X +
								   std::abs(frame.UpVector().Y) * cell.HalfSize.Y +
								   std::abs(frame.LookVector().Y) * cell.HalfSize.Z;
				const float share =
					std::clamp((water->Height - place.Y + tall) / (2.0f * tall), 0.0f, 1.0f) * cell.Volume;
				wet += share;
				speed = speed + water->Velocity * share;
			}
			if (!afloat) continue;
			++boxes;
			const double error = std::abs(wet - part.Submerged) / volume;
			off += error;
			far += error > 0.1 ? 1 : 0;
			if (wet > 0.0f && part.Submerged > 0.0f)
				slow += (speed / wet - part.WaterVelocity).Magnitude() > 0.3f ? 1 : 0;
		}
		INFO(
			boxes << " boxes, off by " << off / double(boxes) << " of their volume, " << far
				  << " by more than a tenth, " << slow << " in water of another speed"
		);
		CHECK(boxes > 200);
		CHECK(off < 0.015 * double(boxes));
		CHECK(far < boxes / 50);
		CHECK(slow < boxes / 50);
	}

	// Hundreds of ponds are found through the ground's squares, as if each had been asked.
	{
		water::WaterField each = field;
		each.Ponds.clear();
		size_t found = 0, other = 0, reached = 0;
		for (uint32_t draw = 0; draw < 2800; draw++) {
			const scene::RiverPond &pond = network.Ponds()[draw % network.Ponds().size()];
			const float reach = draw % 5 == 0 ? 2000.0f : 1.6f * pond.HalfX;
			const Vector3 place{
				pond.X + core::Random::Range(draw, 4, -reach, reach),
				pond.Y - core::Random::Range(draw, 5, 0.0f, 1.0f),
				pond.Z + core::Random::Range(draw, 6, -reach, reach)
			};
			const auto one = field.At(place), all = each.At(place);
			found += all ? 1 : 0;
			other += one.has_value() != all.has_value() || (one && one->Height != all->Height) ? 1 : 0;
			const float size = draw % 7 == 0 ? 20000.0f : core::Random::Range(draw, 7, 0.1f, 300.0f);
			const auto box = core::AABB::FromCentre(place, {size, 1.0f, size});
			reached += each.Reaches(box) ? 1 : 0;
			other += field.Reaches(box) != each.Reaches(box) ? 1 : 0;
		}
		CHECK(found > 200);
		CHECK(reached > 1100);
		CHECK(other == 0);
	}

	// But where a stream has its own bed through that side of the pond.
	CHECK(shelving >= network.Ponds().size() * 8 / 10);

	// A quiet reach in the hills, from a zero close by. Deep enough for what falls into it: no
	// ground is solid here.
	const auto reach = std::ranges::find_if(points, [&](const scene::RiverPoint &point) {
		return point.Depth > 0.6f && point.Y > 10.0f && (&point)[1].Y == point.Y && point.Speed < 0.6f &&
			   field.At({point.X, point.Y, point.Z});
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

	// Other ground: the old rivers stay until the channels of the new ones are made aside.
	const auto old = water::CompileWater(store, 0.0).Bodies.back().Rivers;
	store.GetMutable<scene::Terrain>(terrain)->Seed = 8;
	REQUIRE(scene::TerrainSnapshotOf(store, scene::TerrainWait::Always).Rivers != ground.Rivers);
	size_t bare = 0, tries = 0;
	for (; tries < 5000; tries++) {
		const water::WaterField now = water::CompileWater(store, 0.0, scene::TerrainWait::Never);
		bare += now.Bodies.empty() ? 1 : 0;
		if (!now.Bodies.empty() && now.Bodies.back().Rivers != old) break;
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	}
	CHECK(tries < 5000);
	CHECK(bare == 0);
	CHECK(water::WaterStateOf(store)->Cutting == nullptr);

	// The channels go with the last body that asks for them.
	store.Destroy(body);
	CHECK(water::CompileWater(store, 0.0).Bodies.empty());
	CHECK(water::WaterStateOf(store)->GroundRivers == nullptr);
}

TEST_CASE("painted water floats what is in it, wherever it was put", "[water][buoyancy]") {
	WaterWorld world;
	ecs::Store &store = world.Store;
	store.GetMutable<scene::SmoothTerrain>(scene::TerrainInstanceOf(store))->Smooth = true;
	const auto paint = [&](std::array<double, 3> at, Vector3 half, bool drains = false) {
		REQUIRE(
			scene::EditTerrain(
				store,
				{.Kind = drains ? scene::TerrainEditKind::Subtract : scene::TerrainEditKind::Add,
				 .Shape = scene::TerrainBrushShape::Box,
				 .Centre = at,
				 .Extent = half},
				scene::TerrainMatter::Water
			)
		);
	};
	// A slab in the air from 8 to 14, and a pool under it from -4 to 0.
	paint({0, 11, 0}, {6, 3, 6});
	paint({0, -2, 0}, {6, 2, 6});
	ecs::Entity body;
	store.Each<const scene::WaterBody>([&](ecs::Entity entity, const scene::WaterBody &) { body = entity; });
	store.Set(body, Calm());

	const water::WaterField field = water::CompileWater(store, 0.0);
	REQUIRE(field.Bodies.size() == 1);
	const water::CompiledWater &water = field.Bodies.front();
	CHECK((water.OfGround && water.Painted != nullptr && field.Of(body) == &water));
	CHECK((water.SurfaceArea() == 0.0f && water.Volume() == 0.0f));
	CHECK_FALSE(water::AddWater(store, body, 1.0f, {}, 1.0f));
	const auto top = [&](Vector3 at) {
		const auto sample = field.At(at);
		return sample ? sample->Height : -100.0f;
	};
	CHECK(std::fabs(top({1, 10, 1}) - 14.0f) < 0.05f);
	CHECK(std::fabs(top({1, 40, 1}) - 14.0f) < 0.05f);
	CHECK(std::fabs(top({1, 5, 1})) < 0.05f);
	CHECK(top({1, -5, 1}) == -100.0f);
	CHECK(top({8, 11, 0}) == -100.0f);

	std::vector<water::FloatCell> cells;
	scene::Collider cube;
	cube.Extent = {1.0f, 1.0f, 1.0f};
	water::CutIntoCells(cube, {}, ecs::NULL_ENTITY, cells);
	const auto wet = [&](Vector3 at) {
		return water::Submerge(field, core::CFrame{at}, cells).Submerged;
	};
	CHECK(std::fabs(wet({0, 11, 0}) - 8.0f) < 0.01f);
	CHECK(std::fabs(wet({0, 14.5f, 0}) - 2.0f) < 0.1f);
	CHECK(std::fabs(wet({0, 7.5f, 0}) - 2.0f) < 0.1f);
	CHECK((wet({6, 11, 0}) > 2.0f && wet({6, 11, 0}) < 6.0f));
	CHECK(wet({8.1f, 11, 0}) == 0.0f);

	// One floats in the slab, one falls past it, one sinks out of its bottom into the pool.
	const ecs::Entity crate = world.Box({-2.5f, 10, 0}, {0.5f, 0.5f, 0.5f}, 500.0f);
	const ecs::Entity beside = world.Box({9, 11, 0}, {0.5f, 0.5f, 0.5f}, 100.0f);
	const ecs::Entity stone = world.Box({2.5f, 13, 0}, {0.5f, 0.5f, 0.5f}, 2500.0f);
	world.Run(1.0f);
	CHECK(std::fabs(world.At(beside).Y - 6.1f) < 0.2f);
	world.Run(14.0f);
	CHECK(std::fabs(world.At(crate).Y - 14.0f) < 0.06f);
	CHECK(world.At(stone).Y < 0.0f);

	// A crate asleep on the ground rises when a brush puts water round it, and one far from the
	// brush goes on sleeping.
	const ecs::Entity floor = scene::MakePart(
		store, {.Frame = core::CFrame{{60, -1, 0}}, .Size = {80, 2, 40}}
	);
	store.SetParent(floor, world.Workspace);
	const ecs::Entity near = world.Box({40, 0.5f, 0}, {0.5f, 0.5f, 0.5f}, 500.0f);
	const ecs::Entity far = world.Box({90, 0.5f, 0}, {0.5f, 0.5f, 0.5f}, 500.0f);
	world.Run(6.0f);
	REQUIRE_FALSE(store.Has<scene::Motion>(near));
	REQUIRE_FALSE(store.Has<scene::Motion>(far));
	paint({40, 2, 0}, {6, 2, 6});
	world.Run(6.0f);
	CHECK(std::fabs(world.At(near).Y - 4.0f) < 0.1f);
	CHECK_FALSE(store.Has<scene::Motion>(far));
	// And sinks back when it is drained.
	paint({40, 2, 0}, {9, 5, 9}, true);
	world.Run(4.0f);
	CHECK(std::fabs(world.At(near).Y - 0.5f) < 0.1f);

	// Waves are whole on a level top and gone on a side.
	CHECK(water::PaintedWaveShare(1.0f) == 1.0f);
	CHECK(water::PaintedWaveShare(0.8f) == 0.0f);
	scene::WaterWaves waves;
	waves.Height = 0.5f;
	waves.Length = 6.0f;
	store.Set(body, waves);
	float least = 100.0f, most = -100.0f;
	for (int step = 0; step < 24; ++step) {
		const auto sample = water::CompileWater(store, step * 0.25).At({1, 11, 1});
		REQUIRE(sample.has_value());
		CHECK(sample->WaveShare == 1.0f);
		least = std::min(least, sample->Height), most = std::max(most, sample->Height);
	}
	CAPTURE(least, most);
	CHECK((most - least > 0.2f && most < 15.0f && least > 13.0f));

	// Gone with the body that says how it looks.
	store.GetMutable<scene::WaterBody>(body)->Enabled = false;
	CHECK(water::CompileWater(store, 0.0).Bodies.empty());
}
