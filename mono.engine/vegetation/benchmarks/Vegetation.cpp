// What a plant and a chunk cost, without graphics.

#include "../src/PlantGeometry.hpp"
#include "../src/Publisher.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/SurfaceMasks.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/testing/Bench.hpp>
#include <engine/vegetation/Biomes.hpp>
#include <engine/vegetation/Growth.hpp>
#include <engine/vegetation/Invented.hpp>
#include <engine/vegetation/Layer.hpp>
#include <engine/vegetation/Placement.hpp>
#include <engine/vegetation/Species.hpp>
#include <engine/vegetation/Streaming.hpp>

#include <array>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.vegetation.bench")

namespace {
	using namespace engine::vegetation;

	std::vector<SpeciesRecipe> SpeciesOf(std::string_view biome) {
		std::vector<SpeciesRecipe> species;
		for (const std::string_view name : FindBiome(biome)->Species)
			species.push_back(*FindBuiltInSpecies(name));
		return species;
	}

	// One 16 m chunk on level ground, with its sites laid out beforehand.
	struct Chunk {
		std::vector<SpeciesRecipe> Species;
		PlacementArea Area{{0.0f, 0.0f}, {16.0f, 16.0f}};
		std::array<std::vector<PlantSite>, STRATUM_COUNT> Sites;
		PlacementSettings Settings;

		explicit Chunk(std::string_view biome) : Species(SpeciesOf(biome)) {
			const auto demands = DemandOf(Species, 1.0f);
			for (size_t stratum = 0; stratum < STRATUM_COUNT; ++stratum) {
				const float spacing = demands[stratum].Spacing;
				if (spacing <= 0.0f) continue;
				const PlacementArea reach = Area.Grown(demands[stratum].Margin);
				uint64_t key = stratum << 40;
				for (float z = reach.Minimum.Y; z < reach.Maximum.Y; z += spacing)
					for (float x = reach.Minimum.X; x < reach.Maximum.X; x += spacing)
						Sites[stratum].push_back({.Position = {x, 0.0f, z}, .Key = ++key});
			}
		}
		std::vector<PlantInstance> Place() const {
			std::vector<PlantInstance> plants;
			PlacePlants(Species, Settings, {Sites[0], Sites[1], Sites[2]}, Area, plants);
			return plants;
		}
	};

	const Chunk &Forest() {
		static const Chunk chunk("Temperate Forest");
		return chunk;
	}
	const Chunk &Meadow() {
		static const Chunk chunk("Meadow");
		return chunk;
	}

	void Grow(std::string_view name, size_t iterations) {
		const SpeciesRecipe &recipe = *FindBuiltInSpecies(name);
		for (size_t iteration = 0; iteration < iterations; ++iteration)
			engine::testing::Consume(GrowPlant(recipe, {.Seed = iteration + 1}));
	}

	// A world of generated hills whose layer has grown all it will.
	std::unique_ptr<engine::ecs::Store> SettledHills(const char *name, bool smooth, float far = 0.0f) {
		using namespace engine::scene;
		auto store = std::make_unique<engine::ecs::Store>(name);
		RegisterVegetationClasses();
		InstallServices(*store);
		const engine::ecs::Entity eye = store->Create();
		store->Set(eye, Transform{});
		store->SetResource(ActiveCamera{eye});
		Terrain &terrain = TerrainOf(*store);
		terrain.Seed = 3;
		terrain.Generator = engine::core::Name("Hills");
		terrain.VerticalExtent = 20.0f;
		terrain.Enabled = true;
		if (smooth) store->Set(TerrainInstanceOf(*store), SmoothTerrain{.Smooth = true});
		const engine::ecs::Entity layer = store->CreateInstance(VegetationLayerClass(), "Layer");
		VegetationLayer settings;
		settings.ViewDistance = 64.0f;
		settings.GroundDistance = 24.0f;
		settings.FarDistance = far;
		store->Set(layer, settings);
		store->SetParent(
			layer, ServiceOf(*store, engine::ecs::Classes::Find(engine::core::Name("Workspace")))
		);
		for (int tick = 0; tick < 20000; ++tick) {
			store->AdvanceTick(1.0f / 60.0f);
			StreamVegetation(
				*store, VegetationRole::Presented, {.Chunks = 400, .Individuals = 64, .Plants = 1u << 24}
			);
			if (tick > 12 && StatsOf(*store, layer).Waiting == 0) break;
		}
		return store;
	}
}

BENCH("grow an oak at every level", 8) {
	Grow("Oak", 8);
}

BENCH("grow a pine at every level", 8) {
	Grow("Pine", 8);
}

// Roots like walls under a forked crown: the most wood any built-in tree has.
BENCH("grow a kapok at every level", 8) {
	Grow("Kapok", 8);
}

// Ribs and spines.
BENCH("grow a saguaro at every level", 16) {
	Grow("Saguaro", 16);
}

BENCH("make up a stand of species for a rain forest", 64) {
	for (uint64_t seed = 1; seed <= 64; ++seed)
		for (uint32_t number = 0; number < InventedSpeciesCount("Rain Forest"); ++number)
			engine::testing::Consume(InventSpecies(seed, "Rain Forest", number, 0.5f));
}

// The largest trees seeds make up are the slowest of all to grow.
BENCH("grow the trees of a made up rain forest at every level", 8) {
	static const std::vector<SpeciesRecipe> trees = [] {
		std::vector<SpeciesRecipe> made;
		for (uint64_t seed = 1; seed <= 8; ++seed)
			made.push_back(*InventSpecies(seed, "Rain Forest", 0));
		return made;
	}();
	for (const SpeciesRecipe &tree : trees)
		engine::testing::Consume(GrowPlant(tree, {.Seed = 1}));
}

BENCH("grow a tuft of meadow grass at every level", 256) {
	Grow("Meadow Grass", 256);
}

BENCH("place one chunk of temperate forest", 8) {
	for (size_t iteration = 0; iteration < 8; ++iteration)
		engine::testing::Consume(Forest().Place());
}

BENCH("place one chunk of meadow", 8) {
	for (size_t iteration = 0; iteration < 8; ++iteration)
		engine::testing::Consume(Meadow().Place());
}

BENCH("pack one chunk of meadow into batches", 8) {
	static const std::vector<PlantInstance> plants = Meadow().Place();
	for (size_t iteration = 0; iteration < 8; ++iteration) {
		std::vector<engine::scene::FoliageBatch> batches;
		for (const PackedPlants &packed : PackPlants(plants, {}))
			AppendBatches(engine::core::Name("bench"), packed.Plants, {}, 1.0f, batches);
		engine::testing::Consume(batches);
	}
}

BENCH("mesh an oak's four levels for the renderer", 4) {
	static const SpeciesRecipe &oak = *FindBuiltInSpecies("Oak");
	static const Plant plant = GrowPlant(oak, {.Seed = 1});
	for (size_t iteration = 0; iteration < 4; ++iteration)
		engine::testing::Consume(FoliageMeshesOf(oak, plant));
}

// What a tick costs the owner's thread once everything stands.
BENCH("a tick of a settled layer on generated hills", 256) {
	static const auto world = SettledHills("vegetation.bench", false);
	for (size_t iteration = 0; iteration < 256; ++iteration) {
		world->AdvanceTick(1.0f / 60.0f);
		StreamVegetation(*world, VegetationRole::Presented);
	}
}

BENCH("a tick of a settled layer on smooth hills", 256) {
	static const auto world = SettledHills("vegetation.bench.smooth", true);
	for (size_t iteration = 0; iteration < 256; ++iteration) {
		world->AdvanceTick(1.0f / 60.0f);
		StreamVegetation(*world, VegetationRole::Presented);
	}
}

// Far trees: standing still, and with squares coming and going under a viewer who flies
// a hundred metres a second.
BENCH("a tick of a settled layer with trees to a kilometre", 256) {
	static const auto world = SettledHills("vegetation.bench.far", true, 1000.0f);
	for (size_t iteration = 0; iteration < 256; ++iteration) {
		world->AdvanceTick(1.0f / 60.0f);
		StreamVegetation(*world, VegetationRole::Presented);
	}
}

BENCH("a tick of a flight over trees to a kilometre", 256) {
	static const auto world = SettledHills("vegetation.bench.flight", true, 1000.0f);
	const engine::ecs::Entity eye = world->Resource<engine::scene::ActiveCamera>()->Entity;
	for (size_t iteration = 0; iteration < 256; ++iteration) {
		auto frame = world->Get<engine::scene::Transform>(eye)->Frame;
		frame.Position.X += 100.0f / 60.0f;
		world->Set(eye, engine::scene::Transform{frame});
		world->AdvanceTick(1.0f / 60.0f);
		StreamVegetation(*world, VegetationRole::Presented);
	}
}

// The same on painted parts, which are looked at now and then for having moved.
BENCH("a tick of a settled layer on a hundred painted parts", 256) {
	static const auto world = [] {
		using namespace engine::scene;
		using engine::core::Vector3;
		auto store = std::make_unique<engine::ecs::Store>("vegetation.bench.painted");
		RegisterVegetationClasses();
		InstallServices(*store);
		const engine::ecs::Entity eye = store->Create();
		store->Set(eye, Transform{});
		store->SetResource(ActiveCamera{eye});
		const engine::ecs::Entity workspace =
			ServiceOf(*store, engine::ecs::Classes::Find(engine::core::Name("Workspace")));
		const engine::core::Name mask("vegetation_bench.Mask");
		for (int part = 0; part < 100; ++part) {
			PartDesc desc;
			desc.Size = {8.0f, 1.0f, 8.0f};
			desc.Frame =
				engine::core::CFrame(Vector3{part % 10 * 9.0f - 45.0f, 0.0f, part / 10 * 9.0f - 45.0f});
			const engine::ecs::Entity block = MakePart(*store, desc);
			store->SetParent(block, workspace);
			(void)FillSurface(*store, block, mask, 1.0f, {0.0f, 1.0f, 0.0f});
		}
		const engine::ecs::Entity layer = store->CreateInstance(VegetationLayerClass(), "Layer");
		VegetationLayer settings;
		settings.Mask = mask;
		settings.ViewDistance = 64.0f;
		settings.GroundDistance = 24.0f;
		store->Set(layer, settings);
		store->SetParent(layer, workspace);
		for (int tick = 0; tick < 20000; ++tick) {
			store->AdvanceTick(1.0f / 60.0f);
			StreamVegetation(
				*store, VegetationRole::Presented, {.Chunks = 400, .Individuals = 64, .Plants = 1u << 24}
			);
			if (tick > 12 && StatsOf(*store, layer).Waiting == 0) break;
		}
		return store;
	}();
	for (size_t iteration = 0; iteration < 256; ++iteration) {
		world->AdvanceTick(1.0f / 60.0f);
		StreamVegetation(*world, VegetationRole::Presented);
	}
}
