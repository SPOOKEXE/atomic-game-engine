// What the height of one place costs on each kind of ground, and what it costs to grow an
// island. A chunk asks for some 1,300 heights, and a joining player for hundreds of chunks.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainIsles.hpp>
#include <engine/scene/terrain/TerrainWorks.hpp>
#include <engine/testing/Bench.hpp>

#include <array>
#include <string>

TEST_SUITE_ID("engine.scene.bench.terrain-ground")

using namespace engine;

namespace {
	constexpr int SIDE = 100;

	// The ground of a world of its own.
	scene::TerrainSnapshot Ground(const char *generator, float extent, float rivers, bool works) {
		ecs::Store store(std::string("bench.ground.") + generator);
		scene::RegisterSceneClasses();
		scene::InstallServices(store);
		const ecs::Entity terrain = scene::TerrainInstanceOf(store);
		scene::Terrain &recipe = *store.GetMutable<scene::Terrain>(terrain);
		recipe.Generator = core::Name(generator);
		recipe.Seed = 7;
		recipe.VerticalExtent = extent;
		recipe.Enabled = true;
		scene::SmoothTerrain &settings = *store.GetMutable<scene::SmoothTerrain>(terrain);
		settings.Smooth = true;
		settings.RiverCatchment = rivers;
		if (works) {
			// As an isle with three towns has them: 25 roads, each with two or three pads along it.
			for (int index = 0; index < 25; ++index) {
				const float x = float(index - 12) * 45.0f;
				const ecs::Entity road =
					store.CreateInstance(ecs::Classes::Find(core::Name("TerrainRoad")), "Road");
				store.GetMutable<scene::TerrainRoad>(road)->Points = {
					{x, -600.0f}, {x + 30.0f, 0.0f}, {x, 600.0f}
				};
				store.SetParent(road, terrain);
			}
			for (int index = 0; index < 60; ++index) {
				const ecs::Entity pad =
					store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPad")), "Pad");
				store.GetMutable<scene::TerrainPad>(pad)->Position = {
					float(index % 25 - 12) * 45.0f + 14.0f, 0.0f, float(index / 25) * 200.0f - 200.0f
				};
				store.SetParent(pad, terrain);
			}
		}
		return scene::TerrainSnapshotOf(store);
	}

	void Heights(const scene::TerrainSnapshot &ground) {
		const scene::TerrainField field = ground.Field();
		float sum = 0.0f;
		for (int z = 0; z < SIDE; ++z)
			for (int x = 0; x < SIDE; ++x)
				sum += field.Ground(field.Context, x * 9.7 - 480.0, z * 9.7 - 480.0);
		testing::Consume(sum);
	}
}

BENCH_PER_ITEM("height of the 120 km Island", SIDE *SIDE) {
	static const scene::TerrainSnapshot ground = Ground("Island", 2400.0f, 0.0f, false);
	Heights(ground);
}

BENCH_PER_ITEM("height of an island of 2.4 km", SIDE *SIDE) {
	static const scene::TerrainSnapshot ground = Ground("Isles", 0.0f, 0.0f, false);
	Heights(ground);
}

BENCH_PER_ITEM("height of an island of 2.4 km with streams", SIDE *SIDE) {
	static const scene::TerrainSnapshot ground = Ground("Isles", 0.0f, 0.08f, false);
	Heights(ground);
}

BENCH_PER_ITEM("height of an island of 2.4 km with streams, 25 roads and 60 pads", SIDE *SIDE) {
	static const scene::TerrainSnapshot ground = Ground("Isles", 0.0f, 0.08f, true);
	Heights(ground);
}

BENCH("grow an island of 2.4 km", 1) {
	static uint32_t seed = 100;
	scene::TerrainIsland island;
	island.Seed = ++seed;
	testing::Consume(scene::TerrainIsles::Grow(std::array{island}, 1)->Extent());
}
