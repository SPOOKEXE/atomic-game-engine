// A world's layers grown around its viewers: on generated ground and on paint,
// followed through edits, and the same whatever the machine.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/SurfaceMasks.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/vegetation/Layer.hpp>
#include <engine/vegetation/Streaming.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <map>
#include <set>
#include <thread>

TEST_SUITE_ID("engine.vegetation.streaming")
TEST_DEPENDS("engine.vegetation.placement")
TEST_DEPENDS("engine.vegetation.growth")

using namespace engine::vegetation;
using namespace engine::scene;
using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;

namespace {
	const Name RED("vegetation_streaming_test.Red");
	const Vector3 UP{0.0f, 1.0f, 0.0f};
	// Everything at once, so a test waits for work and not for budgets.
	constexpr VegetationBudget AMPLE{400, 800, 64};

	struct Garden {
		Store World;
		Entity Eye;
		Entity Layer;

		explicit Garden(const char *name, const VegetationLayer &layer = Small()) : World(name) {
			RegisterVegetationClasses();
			InstallServices(World);
			Eye = World.Create();
			World.Set(Eye, Transform{CFrame(Vector3{0.0f, 2.0f, 0.0f})});
			World.SetResource(ActiveCamera{Eye});
			Layer = World.CreateInstance(VegetationLayerClass(), "Layer");
			World.Set(Layer, layer);
			World.SetParent(Layer, Workspace());
		}

		// Few species and a short reach, so a test grows a handful of trees.
		static VegetationLayer Small() {
			VegetationLayer layer;
			layer.Species = "Birch, Meadow Grass, Daisy";
			layer.ViewDistance = 24.0f;
			layer.GroundDistance = 12.0f;
			layer.TemperatureVariation = layer.MoistureVariation = 0.0f;
			return layer;
		}

		Entity Workspace() const {
			return ServiceOf(World, engine::ecs::Classes::Find(Name("Workspace")));
		}
		void Hills() {
			Terrain &recipe = TerrainOf(World);
			recipe.Seed = 3;
			recipe.Generator = Name("Hills");
			recipe.ChunkExtent = 64.0f;
			recipe.ChunkResolution = 16;
			recipe.VerticalExtent = 20.0f;
			recipe.ViewDistance = 100.0f;
			recipe.Enabled = true;
		}
		Entity Block(const Vector3 &size, const Vector3 &at) {
			PartDesc desc;
			desc.Size = size;
			desc.Frame = CFrame(at);
			const Entity block = MakePart(World, desc);
			World.SetParent(block, Workspace());
			return block;
		}
		template <class Edit> void Change(Edit edit) {
			VegetationLayer layer = *World.Get<VegetationLayer>(Layer);
			edit(layer);
			World.Set(Layer, layer);
		}

		void Tick(VegetationRole role = VegetationRole::Presented, const VegetationBudget &budget = AMPLE) {
			World.AdvanceTick(1.0f / 60.0f);
			StreamVegetation(World, role, budget);
		}
		// Ticks until nothing waits.
		void Settle(VegetationRole role = VegetationRole::Presented, const VegetationBudget &budget = AMPLE) {
			for (int tick = 0; tick < 4000; ++tick) {
				Tick(role, budget);
				if (tick > 12 && StatsOf(World, Layer).Waiting == 0) return;
				std::this_thread::sleep_for(std::chrono::microseconds(200));
			}
			FAIL("the layer never finished growing");
		}

		std::map<uint64_t, Entity> Rows(std::string_view klass) {
			std::map<uint64_t, Entity> rows;
			const engine::ecs::ClassId id = engine::ecs::Classes::Find(Name(klass));
			World.Each<const VegetationRow>([&](Entity entity, const VegetationRow &row) {
				if (World.IsA(entity, id) && row.Key != 0) rows.emplace(row.Key, entity);
			});
			return rows;
		}
		// Tiles drawn, by where they are, with what their mesh holds.
		std::map<std::pair<float, float>, uint64_t> Tiles() {
			std::map<uint32_t, uint64_t> meshes;
			World.Each<const EditableMesh>([&](Entity entity, const EditableMesh &mesh) {
				meshes[EditableMeshContentName(World, entity).Id()] = mesh.Signature;
			});
			std::map<std::pair<float, float>, uint64_t> tiles;
			const engine::ecs::ClassId id = engine::ecs::Classes::Find(Name("VegetationPlant"));
			World.Each<const VegetationRow>([&](Entity entity, const VegetationRow &row) {
				if (!World.IsA(entity, id) || row.Key != 0) return;
				const Vector3 at = World.Get<Transform>(entity)->Frame.Position;
				tiles[{at.X, at.Z}] = meshes.at(World.Get<Visual>(entity)->Mesh.Id());
			});
			return tiles;
		}
	};
}

TEST_CASE("a layer grows trees, trunks and ground cover around the viewer", "[vegetation][streaming]") {
	Garden garden("vegetation_streaming.grows");
	Store &store = garden.World;
	garden.Hills();
	garden.Settle();

	const VegetationStats stats = StatsOf(store, garden.Layer);
	CHECK(stats.Chunks >= 9);
	CHECK(stats.Trees > 5);
	CHECK(stats.Trunks == stats.Trees);
	CHECK(stats.GroundPlants > 500);
	CHECK(stats.Tiles > 4);
	CHECK(stats.GroundTriangles > 1000);
	CHECK(stats.MeshBytes > 0);
	CHECK(stats.MeanPlaceMilliseconds > 0.0);

	const auto trees = garden.Rows("VegetationPlant");
	const auto trunks = garden.Rows("VegetationTrunk");
	REQUIRE(trees.size() == stats.Trees);
	const Terrain recipe = TerrainSettings(store);
	for (const auto &[key, tree] : trees) {
		// Drawn, four levels, in the wind, and nothing to physics.
		CHECK_FALSE(store.Has<Collider>(tree));
		const LODCustom *levels = store.Get<LODCustom>(tree);
		REQUIRE(levels != nullptr);
		CHECK(levels->Meshes[2].IsValid());
		CHECK(levels->Ratios[0] > levels->Ratios[2]);
		CHECK(store.Has<MaterialRef>(store.Get<MaterialBinding>(tree)->Material));
		CHECK(engine::ecs::Classes::Describe(store.ClassOf(tree)).RuntimeLocal);
		// Its trunk stands in it, with its foot at the ground.
		REQUIRE(trunks.contains(key));
		const Entity trunk = trunks.at(key);
		CHECK(store.Get<Collider>(trunk)->Shape == ShapeKind::Cylinder);
		const Vector3 at = store.Get<Transform>(trunk)->Frame.Position;
		const float foot = at.Y - store.Get<Collider>(trunk)->Extent.Y;
		const float ground =
			FindTerrainGenerator(recipe.Generator)(recipe.Seed, at.X, at.Z) * recipe.VerticalExtent;
		CHECK(std::abs(foot - ground) < 0.6f);
	}

	// Standing still builds nothing.
	const uint64_t before = store.ComponentChangeVersion<VegetationSpecies>();
	const auto same = garden.Tiles();
	for (int tick = 0; tick < 20; ++tick)
		garden.Tick();
	CHECK(garden.Tiles() == same);
	CHECK(store.ComponentChangeVersion<VegetationSpecies>() == before);

	// Walking away takes the old chunks down.
	store.Set(garden.Eye, Transform{CFrame(Vector3{300.0f, 2.0f, 0.0f})});
	garden.Settle();
	for (const auto &[key, tree] : garden.Rows("VegetationPlant"))
		CHECK(store.Get<Transform>(tree)->Frame.Position.X > 200.0f);
	CHECK(StatsOf(store, garden.Layer).Chunks <= stats.Chunks + 8);

	// Off is gone, and so is a layer that was destroyed.
	garden.Change([](VegetationLayer &layer) { layer.Enabled = false; });
	garden.Tick();
	CHECK(garden.Rows("VegetationPlant").empty());
	CHECK(garden.Tiles().empty());
	CHECK(StatsOf(store, garden.Layer).Chunks == 0);
	garden.Change([](VegetationLayer &layer) { layer.Enabled = true; });
	garden.Settle();
	CHECK_FALSE(garden.Rows("VegetationPlant").empty());
	store.DestroyInstance(garden.Layer);
	garden.Tick();
	CHECK(garden.Rows("VegetationPlant").empty());
	CHECK(garden.Rows("VegetationTrunk").empty());
}

TEST_CASE("a server stands the same trunks its clients see trees on", "[vegetation][streaming]") {
	Garden client("vegetation_streaming.client");
	client.Hills();
	client.Settle();

	Garden server("vegetation_streaming.server");
	server.Hills();
	server.Settle(VegetationRole::Colliders);
	CHECK(StatsOf(server.World, server.Layer).Tiles == 0);
	CHECK(StatsOf(server.World, server.Layer).GroundPlants == 0);
	CHECK(server.Rows("VegetationPlant").empty());
	size_t meshes = 0;
	server.World.Each<const EditableMesh>([&](Entity, const EditableMesh &) { ++meshes; });
	CHECK(meshes == 0);

	const auto seen = client.Rows("VegetationTrunk");
	const auto solid = server.Rows("VegetationTrunk");
	REQUIRE(seen.size() > 5);
	// The server reaches further than this client looks.
	for (const auto &[key, trunk] : seen) {
		REQUIRE(solid.contains(key));
		const Entity other = solid.at(key);
		CHECK(
			client.World.Get<Transform>(trunk)->Frame.Position ==
			server.World.Get<Transform>(other)->Frame.Position
		);
		CHECK(client.World.Get<Collider>(trunk)->Extent == server.World.Get<Collider>(other)->Extent);
	}

	// A small budget changes when, never what.
	Garden slow("vegetation_streaming.slow");
	slow.Hills();
	slow.Settle(VegetationRole::Presented, {});
	CHECK(slow.Tiles() == client.Tiles());
	const auto late = slow.Rows("VegetationTrunk");
	CHECK(late.size() == seen.size());
	for (const auto &[key, trunk] : seen)
		CHECK(late.contains(key));

	// And asking near a point answers what stands there, on either.
	const auto asked = PlantsNear(client.World, {0.0f, 0.0f, 0.0f}, 20.0f, client.Layer, false);
	const auto told = PlantsNear(server.World, {0.0f, 0.0f, 0.0f}, 20.0f, NULL_ENTITY, false);
	REQUIRE(asked.size() == told.size());
	CHECK_FALSE(asked.empty());
	for (size_t index = 0; index < asked.size(); ++index) {
		CHECK(asked[index].Plant.Key == told[index].Plant.Key);
		CHECK(asked[index].Species == "Birch");
		if (index > 0) CHECK(asked[index].Distance >= asked[index - 1].Distance);
		if (std::abs(asked[index].Plant.Position.X) < 16.0f &&
			std::abs(asked[index].Plant.Position.Z) < 16.0f)
			CHECK(seen.contains(asked[index].Plant.Key));
	}
}

TEST_CASE(
	"the workers decide when a picture arrives, and never a trunk", "[vegetation][streaming][threads]"
) {
	struct Workers {
		explicit Workers(unsigned count) {
			engine::parallel::Jobs::Stop();
			if (count > 0) engine::parallel::Jobs::Start(count);
		}
		~Workers() {
			engine::parallel::Jobs::Stop();
		}
	};
	// The tick each trunk stood up on, over a fixed walk.
	const auto walk = [](const char *name) {
		Garden garden(name);
		garden.Hills();
		std::map<uint64_t, int> stood;
		for (int tick = 0; tick < 60; ++tick) {
			garden.World.Set(garden.Eye, Transform{CFrame(Vector3{static_cast<float>(tick), 2.0f, 0.0f})});
			garden.Tick();
			for (const auto &[key, trunk] : garden.Rows("VegetationTrunk"))
				stood.emplace(key, tick);
		}
		return stood;
	};
	const auto grown = [](const char *name) {
		Garden garden(name);
		garden.Hills();
		garden.Settle();
		return garden.Tiles();
	};

	std::map<uint64_t, int> alone;
	std::map<std::pair<float, float>, uint64_t> tiles;
	{
		const Workers none(0);
		alone = walk("vegetation_streaming.alone");
		tiles = grown("vegetation_streaming.grown_alone");
	}
	REQUIRE(alone.size() > 5);
	REQUIRE_FALSE(tiles.empty());
	for (const unsigned count : {1u, 4u, 9u}) {
		INFO(count << " workers");
		const Workers workers(count);
		CHECK(walk("vegetation_streaming.threaded") == alone);
		CHECK(grown("vegetation_streaming.grown_threaded") == tiles);
	}

	// Every background worker is held, so nothing finishes unless it is waited for.
	const Workers workers(6);
	std::atomic<bool> release{false};
	std::atomic<unsigned> held{0};
	engine::parallel::TaskScope busy("busy", engine::parallel::TaskLane::Background);
	for (int index = 0; index < 2; ++index)
		busy.Start("hold", [&] {
			held.fetch_add(1);
			while (!release.load())
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
		});
	while (held.load() < 2)
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	const auto late = walk("vegetation_streaming.held");
	release.store(true);
	busy.Join();
	CHECK(late == alone);
}

TEST_CASE("only what an edit touched is grown again", "[vegetation][streaming]") {
	Garden garden("vegetation_streaming.edits");
	Store &store = garden.World;
	garden.Hills();
	garden.Settle();
	const auto trees = garden.Rows("VegetationPlant");
	const auto tiles = garden.Tiles();

	// Harvest around one tree: it goes with its trunk, the rest keep their parts.
	const auto near = PlantsNear(store, {0.0f, 0.0f, 0.0f}, 20.0f, garden.Layer, false);
	REQUIRE(near.size() > 1);
	uint64_t heard = NextVegetationEvent(store);
	REQUIRE(ClearVegetation(store, garden.Layer, near[0].Plant.Position, 0.5f));
	garden.Settle();
	const auto left = garden.Rows("VegetationPlant");
	CHECK(left.size() == trees.size() - 1);
	CHECK_FALSE(left.contains(near[0].Plant.Key));
	CHECK_FALSE(garden.Rows("VegetationTrunk").contains(near[0].Plant.Key));
	for (const auto &[key, tree] : left)
		CHECK(trees.at(key) == tree);
	CHECK(PlantsNear(store, {0.0f, 0.0f, 0.0f}, 20.0f, garden.Layer, false).size() == near.size() - 1);
	const auto events = TakeVegetationEvents(store, heard);
	REQUIRE(events.size() == 2);
	CHECK(events[0].What == VegetationEvent::Kind::Cleared);
	CHECK(events[0].Layer == garden.Layer);
	CHECK(events[1].What == VegetationEvent::Kind::Grown);
	CHECK(TakeVegetationEvents(store, heard).empty());

	RestoreVegetation(store, garden.Layer);
	garden.Settle();
	CHECK(garden.Rows("VegetationPlant").size() == trees.size());
	CHECK(garden.Tiles() == tiles);

	// Colours change the ground's bytes and leave every tree where it was.
	garden.Change([](VegetationLayer &layer) { layer.LushColour = {0.5f, 0.05f, 0.05f}; });
	garden.Settle();
	CHECK(garden.Tiles() != tiles);
	const auto recoloured = garden.Rows("VegetationPlant");
	REQUIRE(recoloured.size() == trees.size());

	// A species edited in the world is grown by the layers that use it.
	const size_t individuals = StatsOf(store, garden.Layer).Individuals;
	SpeciesRecipe tall = *FindBuiltInSpecies("Birch");
	tall.Height *= 1.5f;
	REQUIRE(StoreSpecies(store, tall) != NULL_ENTITY);
	garden.Settle();
	const auto taller = PlantsNear(store, near[0].Plant.Position, 0.5f, garden.Layer, false);
	REQUIRE(taller.size() == 1);
	CHECK(taller[0].Height > near[0].Height * 1.4f);
	// The old individuals went with the last tree that was one.
	CHECK(StatsOf(store, garden.Layer).Individuals <= individuals);

	garden.Change([](VegetationLayer &layer) { layer.Seed = 99; });
	garden.Settle();
	size_t kept = 0;
	for (const auto &[key, tree] : garden.Rows("VegetationPlant"))
		kept += trees.contains(key) ? 1 : 0;
	CHECK(kept == 0);
	garden.Change([](VegetationLayer &layer) { layer.Density = 0.0f; });
	garden.Settle();
	CHECK(garden.Rows("VegetationPlant").empty());
	CHECK(garden.Tiles().empty());
}

TEST_CASE("plants follow the paint", "[vegetation][streaming][paint]") {
	VegetationLayer layer = Garden::Small();
	layer.Mask = RED;
	Garden garden("vegetation_streaming.paint", layer);
	Store &store = garden.World;
	const Entity floor = garden.Block({40.0f, 2.0f, 40.0f}, {0.0f, -1.0f, 0.0f});
	// No paint, no plants.
	garden.Settle();
	CHECK(StatsOf(store, garden.Layer).Trees == 0);
	CHECK(StatsOf(store, garden.Layer).GroundPlants == 0);

	REQUIRE(FillSurface(store, floor, RED, 1.0f, UP).Surfaces == 1);
	garden.Settle();
	const auto trees = garden.Rows("VegetationPlant");
	const auto tiles = garden.Tiles();
	REQUIRE(trees.size() > 3);
	REQUIRE(tiles.size() > 4);
	for (const auto &[key, tree] : trees) {
		const Vector3 at = store.Get<Transform>(tree)->Frame.Position;
		CHECK(std::abs(at.X) < 24.0f);
	}

	// Erasing a corner takes only that corner's plants.
	MaskBrush brush;
	brush.Mask = RED;
	brush.Radius = 5.0f;
	brush.Hardness = 1.0f;
	brush.Mode = MaskBrushMode::Erase;
	const MaskStamp stamp{{-6.0f, 0.0f, -6.0f}, UP};
	REQUIRE(PaintSurfaces(store, brush, {&stamp, 1}).Surfaces == 1);
	garden.Settle();
	const auto after = garden.Tiles();
	size_t changed = 0;
	for (const auto &[at, content] : tiles) {
		const auto now = after.find(at);
		changed += now == after.end() || now->second != content ? 1 : 0;
	}
	CHECK(changed > 0);
	CHECK(changed < tiles.size());
	for (const PlantNear &plant : PlantsNear(store, {-6.0f, 0.0f, -6.0f}, 4.0f, garden.Layer))
		CHECK(plant.Distance > 3.5f);

	// A surface that is moved keeps its plants once it rests.
	Transform moved = *store.Get<Transform>(floor);
	moved.Frame.Position.Y += 6.0f;
	store.Set(floor, moved);
	for (int tick = 0; tick < 40; ++tick)
		garden.Tick();
	garden.Settle();
	const auto raised = garden.Rows("VegetationTrunk");
	REQUIRE(raised.size() > 2);
	for (const auto &[key, trunk] : raised)
		CHECK(store.Get<Transform>(trunk)->Frame.Position.Y > 5.0f);

	store.DestroyInstance(floor);
	garden.Settle();
	CHECK(garden.Rows("VegetationPlant").empty());
	CHECK(garden.Tiles().empty());
}

TEST_CASE("the world's origin moves under a wood and nothing in it changes", "[vegetation][streaming]") {
	VegetationLayer layer = Garden::Small();
	layer.Mask = RED;
	Garden garden("vegetation_streaming.origin", layer);
	Store &store = garden.World;
	const Entity floor = garden.Block({40.0f, 2.0f, 40.0f}, {0.0f, -1.0f, 0.0f});
	REQUIRE(FillSurface(store, floor, RED, 1.0f, UP).Surfaces == 1);
	REQUIRE(ClearVegetation(store, garden.Layer, {5.0f, 0.0f, 5.0f}, 3.0f));
	garden.Settle();
	const auto before = garden.Rows("VegetationTrunk");
	std::map<uint64_t, Vector3> places;
	for (const auto &[key, trunk] : before)
		places[key] = store.Get<Transform>(trunk)->Frame.Position;
	REQUIRE(places.size() > 2);

	// In the middle of work, which is the hard moment.
	garden.Change([](VegetationLayer &changed) { changed.Season = 0.3f; });
	garden.Tick();
	REQUIRE(engine::world::ShiftWorldOrigin(store, {1, 0, -2}));
	garden.Settle();
	const Vector3 step{-1024.0f, 0.0f, 2048.0f};
	const auto after = garden.Rows("VegetationTrunk");
	CHECK(after.size() == before.size());
	for (const auto &[key, trunk] : after) {
		REQUIRE(places.contains(key));
		CHECK((store.Get<Transform>(trunk)->Frame.Position - places.at(key) - step).Magnitude() < 0.01f);
	}
	CHECK(
		store.Get<VegetationClearings>(garden.Layer)->Spheres[0].Centre == Vector3{-1019.0f, 0.0f, 2053.0f}
	);
}
