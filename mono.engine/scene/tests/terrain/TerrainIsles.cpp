// The islands of the generator `Isles`: the same on every machine, as high and as wide as
// their numbers say, joined where they touch, and changed without a hole in the ground.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/terrain/RiverNetwork.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainIsles.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <functional>
#include <limits>
#include <set>
#include <thread>
#include <utility>
#include <vector>

using namespace engine;
using namespace engine::scene;

TEST_SUITE_ID("engine.scene.terrainisles");
TEST_DEPENDS("engine.scene.rivernetwork");
TEST_TIER("fast");

namespace {
	// Small ones, which grow in a tenth of a second.
	TerrainIsland Islet(uint32_t seed, float x = 0.0f) {
		TerrainIsland island;
		island.Seed = seed;
		island.Position.X = x;
		island.Radius = 400.0f;
		island.Height = 90.0f;
		return island;
	}
	ecs::Entity Put(ecs::Store &store, const TerrainIsland &island) {
		const ecs::Entity made =
			store.CreateInstance(ecs::Classes::Find(core::Name("TerrainIsland")), "Island");
		store.Set(made, island);
		store.SetParent(made, TerrainInstanceOf(store));
		return made;
	}
	void Smooth(ecs::Store &store, float rivers = 0.0f) {
		(void)InstallServices(store);
		const ecs::Entity terrain = TerrainInstanceOf(store);
		Terrain &recipe = *store.GetMutable<Terrain>(terrain);
		recipe.Generator = core::Name("Isles");
		recipe.Enabled = true;
		store.GetMutable<SmoothTerrain>(terrain)->Smooth = true;
		store.GetMutable<SmoothTerrain>(terrain)->RiverCatchment = rivers;
	}
}

TEST_CASE("islands are the same bits everywhere and each number changes them", "[scene][terrain]") {
	const auto hash = [](const TerrainIsles &isles) {
		uint64_t out = 1;
		for (double x = -900.0; x < 900.0; x += 23.0)
			for (double z = -900.0; z < 900.0; z += 19.0)
				out = TerrainMix(out, std::bit_cast<uint32_t>(isles.HeightAt(x, z)));
		return out;
	};
	const TerrainIsland plain = Islet(7);
	const auto first = TerrainIsles::Grow(std::array{plain}, 3);
	// Worked out on one machine, as the hashes of the rivers are.
	CHECK(hash(*first) == 0xc83ed81245686f05ull);
	TerrainIsland wild = Islet(8);
	wild.Mountains = wild.Ruggedness = wild.Coast = wild.Cliffs = wild.Terraces = 1.0f;
	CHECK(hash(*TerrainIsles::Grow(std::array{wild}, 3)) == 0x5df4642fb5b602a8ull);

	std::set<uint64_t> keys{first->Signature()}, looks{hash(*first)};
	std::vector<TerrainIsland> others(11, plain);
	others[0].Seed = 9;
	others[1].Position = {37.0f, 500.0f, 0.0f};
	others[2].Radius = 430.0f;
	others[3].Height = 60.0f;
	others[4].Mountains = 0.9f;
	others[5].Ruggedness = 0.9f;
	others[6].Coast = 0.1f;
	others[7].Cliffs = 0.9f;
	others[8].Beach = 60.0f;
	others[9].Lowland = 0.8f;
	others[10].Terraces = 0.9f;
	for (const TerrainIsland &other : others) {
		const auto made = TerrainIsles::Grow(std::array{other}, 3);
		CHECK(made->Signature() == TerrainIslesSignature(std::array{other}, 3));
		keys.insert(made->Signature());
		looks.insert(hash(*made));
	}
	const auto reseeded = TerrainIsles::Grow(std::array{plain}, 4);
	keys.insert(reseeded->Signature()), looks.insert(hash(*reseeded));
	CHECK(keys.size() == 13);
	CHECK(looks.size() == 13);
	// Its Y says nothing.
	TerrainIsland lifted = plain;
	lifted.Position.Y = 90.0f;
	CHECK(TerrainIsles::Grow(std::array{lifted}, 3)->Signature() == first->Signature());
}

TEST_CASE("an island is as high and as wide as it says and the sea lies round it", "[scene][terrain]") {
	for (const uint32_t seed : {1u, 2u, 3u}) {
		INFO("seed " << seed);
		TerrainIsland island;
		island.Seed = seed;
		const auto isles = TerrainIsles::Grow(std::array{island}, 1);
		double land = 0.0, top = -1.0e9, low = 1.0e9, beach = 0.0;
		constexpr double STEP = 20.0;
		const double half = isles->Half();
		for (double x = -half; x < half; x += STEP)
			for (double z = -half; z < half; z += STEP) {
				const double height = isles->HeightAt(x, z);
				REQUIRE(std::isfinite(height));
				land += height > 0.0 ? STEP * STEP : 0.0;
				beach += height > 0.3 && height < 3.0 ? STEP * STEP : 0.0;
				top = std::max(top, height), low = std::min(low, height);
				if (std::max(std::abs(x), std::abs(z)) > half - 2.0 * STEP) REQUIRE(height < -4.0);
			}
		CHECK(top > 0.9 * island.Height);
		CHECK(top < 1.1 * island.Height);
		CHECK(std::max(top, -low) <= isles->Extent());
		const double round = 3.14159 * island.Radius * island.Radius;
		CHECK(land > 0.75 * round);
		CHECK(land < 1.35 * round);
		CHECK(beach > 20'000.0);
	}
}

TEST_CASE("as much of an island is gentle as its lowland says", "[scene][terrain]") {
	double before = 0.0;
	for (const float share : {0.0f, 0.4f, 0.8f}) {
		TerrainIsland island = Islet(5);
		island.Radius = 800.0f;
		island.Height = 220.0f;
		island.Cliffs = 0.0f;
		island.Lowland = share;
		const auto isles = TerrainIsles::Grow(std::array{island}, 1);
		constexpr double STEP = 16.0;
		double land = 0.0, gentle = 0.0;
		for (double x = -1200.0; x < 1200.0; x += STEP)
			for (double z = -1200.0; z < 1200.0; z += STEP) {
				if (isles->HeightAt(x, z) < 2.0f) continue;
				const double along = isles->HeightAt(x + 6.0, z) - isles->HeightAt(x - 6.0, z);
				const double across = isles->HeightAt(x, z + 6.0) - isles->HeightAt(x, z - 6.0);
				land += 1.0;
				// A quarter is 14 degrees, on which a house still stands.
				gentle += std::hypot(along, across) / 12.0 < 0.25 ? 1.0 : 0.0;
			}
		REQUIRE(land > 0.0);
		INFO("lowland " << share << ": " << gentle / land << " is gentle");
		CHECK(gentle / land > 0.75 * share);
		CHECK(gentle / land > before + 0.1);
		before = gentle / land;
	}
}

TEST_CASE("islands that touch are one land and the sea bed shelves between others", "[scene][terrain]") {
	const auto touching = TerrainIsles::Grow(std::array{Islet(1), Islet(2, 620.0f)}, 1);
	double jump = 0.0;
	for (double z = -300.0; z < 300.0; z += 9.7)
		for (double x = 100.0; x < 520.0; x += 1.3)
			jump =
				std::max(jump, std::abs(double(touching->HeightAt(x + 0.05, z)) - touching->HeightAt(x, z)));
	// A cliff may be steep, and none is a step.
	CHECK(jump < 0.6);
	CHECK(touching->HeightAt(310.0, 0.0) > 0.0f);

	const auto apart = TerrainIsles::Grow(std::array{Islet(1), Islet(2, 1500.0f)}, 1);
	const auto alone = TerrainIsles::Grow(std::array{Islet(1)}, 1);
	double between = -1.0e9;
	for (double z = -100.0; z < 100.0; z += 10.0)
		between = std::max(between, double(apart->HeightAt(750.0, z)));
	CHECK(between < -3.0);
	// Shallower than the open sea on the other side as far out.
	CHECK(apart->HeightAt(750.0, 0.0) > alone->HeightAt(-1400.0, 0.0));
	// Land away from the other island is what it is alone.
	CHECK(apart->HeightAt(-120.0, 40.0) == alone->HeightAt(-120.0, 40.0));
}

TEST_CASE("nonsense makes an island all the same", "[scene][terrain]") {
	constexpr float NONE = std::numeric_limits<float>::quiet_NaN();
	TerrainIsland bad;
	bad.Position = {NONE, NONE, 1.0e30f};
	bad.Radius = 0.0f;
	bad.Height = std::numeric_limits<float>::infinity();
	bad.Mountains = bad.Ruggedness = bad.Coast = NONE;
	bad.Cliffs = -4.0f;
	bad.Beach = 1.0e9f;
	bad.Lowland = bad.Terraces = 7.0f;
	const TerrainIsland clean = SanitizedIsland(bad);
	CHECK(SanitizedIsland(clean) == clean);
	CHECK(clean.Radius == ISLAND_RADIUS[0]);
	CHECK(clean.Position.Z == ISLAND_PLACE[1]);
	CHECK(clean.Mountains == TerrainIsland{}.Mountains);
	const auto isles = TerrainIsles::Grow(std::array{bad}, 1);
	CHECK(std::isfinite(isles->HeightAt(clean.Position.X, clean.Position.Z)));
	CHECK(std::isfinite(isles->HeightAt(double(NONE), 0.0)));
	CHECK(std::isfinite(isles->HeightAt(1.0e300, -1.0e300)));
	// All low, all cliff, no lowland at all.
	for (const float share : {0.0f, 1.0f}) {
		TerrainIsland all = Islet(3);
		all.Lowland = all.Cliffs = all.Coast = share;
		const auto made = TerrainIsles::Grow(std::array{all}, 1);
		float top = 0.0f;
		for (double x = -300.0; x < 300.0; x += 15.0)
			for (double z = -300.0; z < 300.0; z += 15.0)
				top = std::max(top, made->HeightAt(x, z));
		CHECK(top > 40.0f);
	}
}

TEST_CASE("the streams of an island reach the sea or a pond", "[scene][terrain]") {
	ecs::Store store("isle rivers");
	Smooth(store, 0.08f);
	TerrainIsland island;
	island.Radius = 900.0f;
	(void)Put(store, island);
	const TerrainSnapshot ground = TerrainSnapshotOf(store);
	REQUIRE(ground.Isles != nullptr);
	REQUIRE(ground.Rivers != nullptr);
	double metres = 0.0;
	size_t mouths = 0;
	for (const RiverStretch &reach : ground.Rivers->Stretches()) {
		const auto line = ground.Rivers->Points().subspan(reach.First, reach.Count);
		for (size_t at = 1; at < line.size(); ++at) {
			metres += std::hypot(double(line[at].X) - line[at - 1].X, double(line[at].Z) - line[at - 1].Z);
			// Water runs down.
			CHECK(line[at].Y <= line[at - 1].Y + 0.01f);
		}
		if (reach.Into != RiverStretch::NOWHERE) continue;
		const bool still = std::ranges::any_of(ground.Rivers->Ponds(), [&](const RiverPond &pond) {
			return std::hypot(pond.X - line.back().X, pond.Z - line.back().Z) <
				   pond.HalfX + pond.HalfZ + 4.0f;
		});
		INFO("ends at " << line.back().X << ", " << line.back().Y << ", " << line.back().Z);
		CHECK((still || line.back().Y < 1.0f));
		mouths += line.back().Y < 1.0f ? 1 : 0;
	}
	INFO(metres << " m of streams, " << mouths << " mouths");
	CHECK(metres > 1500.0);
	CHECK(mouths >= 2);
	// Its bed lies under the land beside it.
	const auto points = ground.Rivers->Points();
	const RiverPoint &middle = points[points.size() / 2];
	CHECK(ground.Rivers->Carve(middle.X, middle.Z, ground.LandAt(middle.X, middle.Z)) < middle.Y + 0.2f);
}

TEST_CASE("a world keeps its ground until a changed island has grown", "[scene][terrain]") {
	ecs::Store store("isles change");
	Smooth(store);
	const ecs::Entity island = Put(store, Islet(5));
	const TerrainSnapshot before = TerrainSnapshotOf(store);
	REQUIRE(before.Isles != nullptr);
	CHECK_FALSE(before.Growing);
	const float height = before.LandAt(20.0, 30.0);
	CHECK(height > 0.0f);

	TerrainIsland changed = Islet(6);
	store.Set(island, changed);
	TerrainSnapshot now = TerrainSnapshotOf(store, TerrainWait::Never);
	size_t waited = 0;
	// What was there is there until it is replaced at one stroke.
	while (now.Growing) {
		REQUIRE(now.Recipe == before.Recipe);
		REQUIRE(now.LandAt(20.0, 30.0) == height);
		REQUIRE(++waited < 20'000);
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
		now = TerrainSnapshotOf(store, TerrainWait::Never);
	}
	CHECK(now.Recipe != before.Recipe);
	CHECK(now.Isles->Signature() == TerrainIslesSignature(std::array{changed}, now.Seed));

	// One without a place under the Terrain is no land, and the order they came in says nothing.
	const ecs::Entity second = Put(store, Islet(9, 700.0f));
	const uint64_t both = TerrainSnapshotOf(store).Recipe;
	store.SetParent(second, ecs::NULL_ENTITY);
	CHECK(TerrainSnapshotOf(store).Recipe == now.Recipe);
	ecs::Store other("isles other order");
	Smooth(other);
	(void)Put(other, Islet(9, 700.0f));
	(void)Put(other, changed);
	CHECK(TerrainSnapshotOf(other).Recipe == both);
	// Without any there is the one of default numbers.
	store.DestroyInstance(island);
	store.DestroyInstance(second);
	const TerrainSnapshot none = TerrainSnapshotOf(store);
	REQUIRE(none.Isles != nullptr);
	CHECK(none.Isles->Half() > 1200.0);
}
