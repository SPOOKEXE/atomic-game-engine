// A world's layers grown around its viewers: on generated ground and on paint,
// followed through edits, and the same whatever the machine.

#include "../src/Publisher.hpp"
#include "../src/Sites.hpp"

#include <engine/core/FrameGraph.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/scene/CollisionShapes.hpp>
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
#include <engine/scene/foliage/FoliageField.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/terrain/RiverNetwork.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainWorks.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/vegetation/Biomes.hpp>
#include <engine/vegetation/Layer.hpp>
#include <engine/vegetation/Streaming.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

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
	constexpr VegetationBudget AMPLE{.Chunks = 400, .Individuals = 64, .Plants = 1u << 24};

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
			// The tests of far trees ask for them.
			layer.FarDistance = 0.0f;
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
		// Ticks until nothing waits. The limit is long, for workers on a machine in use may hardly run.
		void Settle(VegetationRole role = VegetationRole::Presented, const VegetationBudget &budget = AMPLE) {
			const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(60);
			for (int tick = 0; tick < 4000 || std::chrono::steady_clock::now() < until; ++tick) {
				Tick(role, budget);
				if (tick > 12 && StatsOf(World, Layer).Waiting == 0) return;
				std::this_thread::sleep_for(std::chrono::microseconds(200));
			}
			FAIL("the layer never finished growing");
		}

		// One row a plant: of a trunk in several pieces the lowest.
		std::map<uint64_t, Entity> Rows(std::string_view klass) {
			std::map<uint64_t, Entity> rows;
			const engine::ecs::ClassId id = engine::ecs::Classes::Find(Name(klass));
			const auto foot = [&](Entity entity) {
				const auto *solid = World.Get<Collider>(entity);
				const auto *place = World.Get<Transform>(entity);
				return solid && place ? place->Frame.PointToWorldSpace({0.0f, -solid->Extent.Y, 0.0f}).Y
									  : 0.0f;
			};
			World.Each<const VegetationRow>([&](Entity entity, const VegetationRow &row) {
				if (!World.IsA(entity, id) || row.Key == 0) return;
				const auto [held, first] = rows.emplace(row.Key, entity);
				if (!first && foot(entity) < foot(held->second)) held->second = entity;
			});
			return rows;
		}
		// One plant as the renderer is told of it, in the world.
		struct Drawn {
			Vector3 At;
			FoliageInstance Plant;
			FoliageSpecies Kind;
		};
		std::vector<Drawn> Plants(bool woody) {
			std::vector<Drawn> out;
			World.Each<const FoliageField, const VegetationRow>(
				[&](Entity entity, const FoliageField &field, const VegetationRow &) {
					const CFrame frame = World.Get<Transform>(entity)->Frame;
					for (const FoliageBatch &batch : field.Batches) {
						const FoliageSpecies *kind = FindFoliageSpecies(World, entity, batch.Species);
						REQUIRE(kind != nullptr);
						if (kind->CastShadow != woody) continue;
						for (const FoliageInstance &plant : *batch.Instances)
							out.push_back({frame.PointToWorldSpace(plant.Position), plant, *kind});
					}
				}
			);
			return out;
		}
		// Where trees and shrubs are drawn, to a centimetre.
		std::set<std::array<int, 3>> Trees() {
			std::set<std::array<int, 3>> out;
			for (const Drawn &tree : Plants(true))
				out.insert(Place(tree.At));
			return out;
		}
		static std::array<int, 3> Place(const Vector3 &at) {
			const auto rounded = [](float value) { return static_cast<int>(std::lround(value * 100.0f)); };
			return {rounded(at.X), rounded(at.Y), rounded(at.Z)};
		}
		// Everything drawn, by where its field stands and what its finest mesh holds.
		// Which name an individual got depends on which worker was first.
		std::map<std::pair<float, float>, std::map<uint64_t, uint64_t>> Picture() {
			std::map<uint32_t, uint64_t> meshes;
			World.Each<const EditableMesh>([&](Entity entity, const EditableMesh &mesh) {
				meshes[EditableMeshContentName(World, entity).Id()] = mesh.Signature;
			});
			std::map<std::pair<float, float>, std::map<uint64_t, uint64_t>> picture;
			World.Each<const FoliageField, const VegetationRow>(
				[&](Entity entity, const FoliageField &field, const VegetationRow &) {
					const Vector3 at = World.Get<Transform>(entity)->Frame.Position;
					for (const FoliageBatch &batch : field.Batches) {
						const FoliageSpecies *kind = FindFoliageSpecies(World, entity, batch.Species);
						REQUIRE(kind != nullptr);
						uint64_t content = 0;
						for (const std::byte byte : PackFoliageInstances(*batch.Instances))
							content = content * 1099511628211u + static_cast<uint64_t>(byte) + 1;
						picture[{at.X, at.Z}][meshes.at(kind->Meshes[0].Id())] += content;
					}
				}
			);
			return picture;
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
	// A bent stem is solid in a few pieces.
	CHECK(stats.Trunks >= stats.Trees);
	CHECK(stats.Trunks <= stats.Trees * 5);
	CHECK(stats.GroundPlants > 500);
	CHECK(stats.Fields > 1);
	CHECK(stats.Batches > stats.Fields);
	CHECK(stats.Undrawn == 0);
	CHECK(stats.Triangles > 1000);
	CHECK(stats.PlantBytes > stats.GroundPlants * sizeof(FoliageInstance));
	CHECK(stats.MeshBytes > 0);
	CHECK(stats.MeanPlaceMilliseconds > 0.0);

	const auto trees = garden.Plants(true);
	const auto trunks = garden.Rows("VegetationTrunk");
	REQUIRE(trees.size() == stats.Trees);
	CHECK(garden.Plants(false).size() == stats.GroundPlants);
	const Terrain recipe = TerrainSettings(store);
	std::set<std::array<int, 3>> feet;
	for (const auto &[key, trunk] : trunks) {
		// Its trunk stands in it, with its foot at the ground.
		CHECK(store.Get<Collider>(trunk)->Shape == ShapeKind::Cylinder);
		const Vector3 at = store.Get<Transform>(trunk)->Frame.PointToWorldSpace(
			{0.0f, -store.Get<Collider>(trunk)->Extent.Y, 0.0f}
		);
		const float ground =
			FindTerrainGenerator(recipe.Generator)(recipe.Seed, at.X, at.Z) * recipe.VerticalExtent;
		CHECK(std::abs(at.Y - ground) < 0.6f);
		feet.insert(Garden::Place(at));
	}
	for (const Garden::Drawn &tree : trees) {
		// Four levels that take over in turn, and gone where the chunks end.
		for (const Name &mesh : tree.Kind.Meshes)
			CHECK(mesh.IsValid());
		CHECK(tree.Kind.LodDistances[0] < tree.Kind.LodDistances[1]);
		CHECK(tree.Kind.LodDistances[1] < tree.Kind.LodDistances[2]);
		CHECK(tree.Kind.CullDistance * tree.Plant.Scale <= 24.0f);
		CHECK(tree.Plant.WindWeight > 0);
		CHECK(tree.Kind.Translucency == FindBuiltInSpecies("Birch")->Translucency);
		const std::array<int, 3> at = Garden::Place(tree.At);
		CHECK(std::ranges::any_of(feet, [&](const std::array<int, 3> &foot) {
			return std::abs(foot[0] - at[0]) < 3 && std::abs(foot[1] - at[1]) < 3 &&
				   std::abs(foot[2] - at[2]) < 3;
		}));
	}
	// A bush is lower than a tree, and keeps its leaves as far as the grass round it.
	{
		VegetationLayer bushes = Garden::Small();
		bushes.Species = "Gorse, Meadow Grass";
		Garden low("vegetation_streaming.low", bushes);
		low.Hills();
		low.Settle();
		const auto grown = low.Plants(true), grass = low.Plants(false);
		REQUIRE(!grown.empty());
		REQUIRE(!grass.empty());
		CHECK(std::ranges::all_of(grown, [&](const Garden::Drawn &bush) {
			return bush.Kind.LodDistances == grass[0].Kind.LodDistances;
		}));
	}
	// Grass is drawn no further than it grows, thins on the way and has no shadow.
	std::set<float> ends;
	for (const Garden::Drawn &plant : garden.Plants(false)) {
		CHECK(plant.Kind.CullDistance * plant.Plant.Scale <= 12.0f);
		ends.insert(plant.Kind.CullDistance);
	}
	CHECK(ends.size() >= 3);
	store.Each<const FoliageField, const VegetationRow>(
		[&](Entity field, const FoliageField &, const VegetationRow &row) {
			CHECK(row.Layer == garden.Layer);
			CHECK(store.ParentOf(field) == garden.Layer);
			CHECK(engine::ecs::Classes::Describe(store.ClassOf(field)).RuntimeLocal);
			CHECK_FALSE(store.Has<Collider>(field));
		}
	);

	// Standing still builds nothing.
	const auto same = garden.Picture();
	store.Observe<FoliageField>();
	store.Observe<EditableMesh>();
	const uint64_t fields = store.ComponentChangeVersion<FoliageField>();
	const uint64_t meshes = store.ComponentChangeVersion<EditableMesh>();
	for (int tick = 0; tick < 20; ++tick)
		garden.Tick();
	CHECK(garden.Picture() == same);
	CHECK(store.ComponentChangeVersion<FoliageField>() == fields);
	CHECK(store.ComponentChangeVersion<EditableMesh>() == meshes);

	// Walking away takes the old chunks down.
	store.Set(garden.Eye, Transform{CFrame(Vector3{300.0f, 2.0f, 0.0f})});
	garden.Settle();
	for (const Garden::Drawn &tree : garden.Plants(true))
		CHECK(tree.At.X > 200.0f);
	CHECK(StatsOf(store, garden.Layer).Chunks <= stats.Chunks + 8);

	// Off is gone, and so is a layer that was destroyed.
	garden.Change([](VegetationLayer &layer) { layer.Enabled = false; });
	garden.Tick();
	CHECK(garden.Trees().empty());
	CHECK(garden.Picture().empty());
	CHECK(StatsOf(store, garden.Layer).Chunks == 0);
	garden.Change([](VegetationLayer &layer) { layer.Enabled = true; });
	garden.Settle();
	CHECK_FALSE(garden.Trees().empty());
	store.DestroyInstance(garden.Layer);
	garden.Tick();
	CHECK(garden.Trees().empty());
	CHECK(garden.Rows("VegetationTrunk").empty());
}

TEST_CASE("a server stands the same trunks its clients see trees on", "[vegetation][streaming]") {
	Garden client("vegetation_streaming.client");
	client.Hills();
	client.Settle();

	Garden server("vegetation_streaming.server");
	server.Hills();
	server.Settle(VegetationRole::Colliders);
	CHECK(StatsOf(server.World, server.Layer).Fields == 0);
	CHECK(StatsOf(server.World, server.Layer).GroundPlants == 0);
	CHECK(server.Trees().empty());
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
	CHECK(slow.Picture() == client.Picture());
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
		return garden.Picture();
	};

	std::map<uint64_t, int> alone;
	std::map<std::pair<float, float>, std::map<uint64_t, uint64_t>> picture;
	{
		const Workers none(0);
		alone = walk("vegetation_streaming.alone");
		picture = grown("vegetation_streaming.grown_alone");
	}
	REQUIRE(alone.size() > 5);
	REQUIRE_FALSE(picture.empty());
	for (const unsigned count : {1u, 4u, 9u}) {
		INFO(count << " workers");
		const Workers workers(count);
		CHECK(walk("vegetation_streaming.threaded") == alone);
		CHECK(grown("vegetation_streaming.grown_threaded") == picture);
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

TEST_CASE("bushes up to three metres and a half give way and trees do not", "[vegetation][streaming]") {
	const auto strengths = [](const char *species, float height) {
		VegetationLayer layer = Garden::Small();
		layer.Species = species;
		layer.Density = 3.0f;
		layer.TrailSeconds = 30.0f;
		Garden garden("vegetation_streaming.gives", layer);
		garden.Hills();
		SpeciesRecipe recipe = *FindBuiltInSpecies(species);
		if (height > 0.0f) recipe.Height = height;
		// Hazel grows under trees, and none stand here.
		recipe.Light = {0.0f, 0.1f, 1.0f, 1.1f};
		REQUIRE(StoreSpecies(garden.World, recipe) != NULL_ENTITY);
		garden.Settle();
		std::set<float> found;
		for (const Garden::Drawn &plant : garden.Plants(true)) {
			found.insert(plant.Kind.BendStrength);
			// What does not give way has no trail either.
			CHECK(plant.Kind.TrailSeconds == (plant.Kind.BendStrength > 0.0f ? 30.0f : 0.0f));
		}
		REQUIRE_FALSE(found.empty());
		return found;
	};
	CHECK(*strengths("Hazel", 0.0f).begin() > 0.9f);
	CHECK(*strengths("Hazel", 3.4f).begin() > 0.9f);
	CHECK(*strengths("Hazel", 5.0f).rbegin() == 0.0f);
	CHECK(*strengths("Birch", 0.0f).rbegin() == 0.0f);
}

TEST_CASE("what stands round a viewer is told as it would be worked out", "[vegetation][streaming]") {
	Garden garden("vegetation_streaming.standing");
	Store &store = garden.World;
	garden.Hills();
	CHECK(StandingPlantsNear(store, {}, 9.0f).empty());
	garden.Settle();
	const auto same = [&](const Vector3 &centre, bool ground) {
		auto exact = PlantsNear(store, centre, 9.0f, garden.Layer, ground);
		auto told = StandingPlantsNear(store, centre, 9.0f, garden.Layer, ground);
		CHECK(StandingPlantsNear(store, centre, 9.0f, NULL_ENTITY, ground).size() == told.size());
		// Which side of the rim a plant on it falls is a matter of rounding.
		for (auto *plants : {&exact, &told})
			std::erase_if(*plants, [](const PlantNear &plant) { return plant.Distance > 8.99f; });
		REQUIRE(told.size() == exact.size());
		for (size_t index = 0; index < told.size(); ++index) {
			// Packed in the region's frame, a blade may lie a hair off and so change places.
			CHECK(std::abs(told[index].Distance - exact[index].Distance) < 1e-3f);
			const auto twin = std::ranges::find_if(exact, [&](const PlantNear &other) {
				return other.Species == told[index].Species &&
					   (other.Plant.Position - told[index].Plant.Position).Magnitude() < 1e-3f;
			});
			REQUIRE(twin != exact.end());
			CHECK(told[index].Layer == garden.Layer);
			CHECK(told[index].Plant.Layer == twin->Plant.Layer);
			CHECK(std::abs(told[index].Height - twin->Height) < 1e-3f);
			CHECK((told[index].Plant.Up - twin->Plant.Up).Magnitude() < 1e-3f);
		}
		return told.size();
	};
	const Terrain hills = TerrainSettings(store);
	const float ground = FindTerrainGenerator(hills.Generator)(hills.Seed, 2.0f, 1.0f) * hills.VerticalExtent;
	const Vector3 near{2.0f, ground, 1.0f};
	const size_t trees = same(near, false);
	CHECK(trees > 0);
	const size_t all = same(near, true);
	CHECK(all > trees + 50);

	// What is taken is gone at once, before anything is grown again.
	REQUIRE(ClearVegetation(store, garden.Layer, near, 3.0f));
	garden.Tick();
	CHECK(same(near, true) < all);
	RestoreVegetation(store, garden.Layer);
	garden.Settle();
	CHECK(same(near, true) == all);

	// A moved origin moves the answer with it.
	REQUIRE(engine::world::ShiftWorldOrigin(store, {1, 0, 0}));
	garden.Settle();
	const size_t moved = same(near - Vector3{engine::world::DEFAULT_ORIGIN_STEP, 0.0f, 0.0f}, true);
	CHECK(moved + 3 > all);
	CHECK(moved < all + 3);

	// Nothing stands where nobody looks, and nonsense has no answer.
	CHECK(StandingPlantsNear(store, {900.0f, 0.0f, 0.0f}, 9.0f).empty());
	CHECK(StandingPlantsNear(store, near, -1.0f).empty());
	CHECK(StandingPlantsNear(store, {std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f}, 9.0f).empty());
}

TEST_CASE("only what an edit touched is grown again", "[vegetation][streaming]") {
	Garden garden("vegetation_streaming.edits");
	Store &store = garden.World;
	garden.Hills();
	garden.Settle();
	const auto trees = garden.Trees();
	const auto picture = garden.Picture();

	// Harvest around one tree: it goes with its trunk, the rest stay where they were.
	const auto near = PlantsNear(store, {0.0f, 0.0f, 0.0f}, 20.0f, garden.Layer, false);
	REQUIRE(near.size() > 1);
	uint64_t heard = NextVegetationEvent(store);
	REQUIRE(ClearVegetation(store, garden.Layer, near[0].Plant.Position, 0.5f));
	garden.Settle();
	const auto left = garden.Trees();
	CHECK(left.size() == trees.size() - 1);
	CHECK_FALSE(left.contains(Garden::Place(near[0].Plant.Position)));
	CHECK_FALSE(garden.Rows("VegetationTrunk").contains(near[0].Plant.Key));
	CHECK(std::ranges::includes(trees, left));
	CHECK(PlantsNear(store, {0.0f, 0.0f, 0.0f}, 20.0f, garden.Layer, false).size() == near.size() - 1);
	const auto events = TakeVegetationEvents(store, heard);
	REQUIRE(events.size() == 2);
	CHECK(events[0].What == VegetationEvent::Kind::Cleared);
	CHECK(events[0].Layer == garden.Layer);
	CHECK(events[1].What == VegetationEvent::Kind::Grown);
	CHECK(TakeVegetationEvents(store, heard).empty());

	RestoreVegetation(store, garden.Layer);
	garden.Settle();
	CHECK(garden.Trees().size() == trees.size());
	CHECK(garden.Picture() == picture);

	// Colours change the ground's bytes and leave every tree where it was.
	garden.Change([](VegetationLayer &layer) { layer.LushColour = {0.5f, 0.05f, 0.05f}; });
	garden.Settle();
	CHECK(garden.Picture() != picture);
	CHECK(garden.Trees() == trees);

	// Wind and distances are told to the plants that stand.
	garden.Change([](VegetationLayer &layer) {
		layer.Wind = 0.0f;
		layer.ViewDistance = 23.0f;
	});
	garden.Settle();
	CHECK(garden.Trees() == trees);
	for (const Garden::Drawn &tree : garden.Plants(true)) {
		CHECK(tree.Plant.WindWeight == 0);
		CHECK(tree.Kind.CullDistance * tree.Plant.Scale <= 23.0f);
	}
	garden.Change([](VegetationLayer &layer) { layer.ViewDistance = 24.0f; });

	// Grass gives way to characters as far as its layer lets it, and trees do not.
	const auto bends = [&](bool woody) {
		garden.Tick();
		std::set<float> strengths;
		for (const Garden::Drawn &plant : garden.Plants(woody))
			strengths.insert(plant.Kind.BendStrength);
		return strengths;
	};
	REQUIRE_FALSE(bends(false).empty());
	const float most = *bends(false).rbegin();
	CHECK(*bends(false).begin() > 0.5f);
	CHECK(bends(true) == std::set<float>{0.0f});
	const auto standing = garden.Picture();
	garden.Change([](VegetationLayer &layer) { layer.BendStrength = 0.5f; });
	CHECK(*bends(false).rbegin() == most * 0.5f);
	// What gives way keeps a trail as long as its layer says, and nothing else does.
	const auto trails = [&](bool woody) {
		garden.Tick();
		std::set<float> seconds;
		for (const Garden::Drawn &plant : garden.Plants(woody))
			seconds.insert(plant.Kind.TrailSeconds);
		return seconds;
	};
	CHECK(trails(false) == std::set<float>{0.0f});
	CHECK(TrailSecondsOf(store) == 0.0f);
	garden.Change([](VegetationLayer &layer) { layer.TrailSeconds = 60.0f; });
	CHECK(trails(false) == std::set<float>{60.0f});
	CHECK(trails(true) == std::set<float>{0.0f});
	CHECK(TrailSecondsOf(store) == 60.0f);
	garden.Change([](VegetationLayer &layer) { layer.Bend = false; });
	CHECK(bends(false) == std::set<float>{0.0f});
	CHECK(trails(false) == std::set<float>{0.0f});
	CHECK(TrailSecondsOf(store) == 0.0f);
	CHECK(garden.Picture() == standing);

	// So is how much their leaves shade each other, and nothing is grown for it.
	garden.Settle();
	const auto grownBefore = StatsOf(store, garden.Layer).Individuals;
	const auto lit = garden.Picture();
	for (const auto &[given, told] : std::initializer_list<std::pair<float, float>>{
			 {1.0f, 1.0f},
			 {0.5f, 0.5f},
			 {7.0f, 1.0f},
			 {std::numeric_limits<float>::infinity(), 0.0f},
			 {0.0f, 0.0f}
		 }) {
		INFO("given " << given);
		garden.Change([given](VegetationLayer &layer) { layer.CrownShade = given; });
		garden.Settle();
		CHECK(garden.Trees() == trees);
		CHECK(garden.Picture() == lit);
		CHECK(StatsOf(store, garden.Layer).Individuals == grownBefore);
		size_t seen = 0;
		for (const bool woody : {true, false})
			for (const Garden::Drawn &plant : garden.Plants(woody)) {
				CHECK(plant.Kind.CrownShade == told);
				++seen;
			}
		CHECK(seen > 0);
	}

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
	for (const std::array<int, 3> &tree : garden.Trees())
		kept += trees.contains(tree) ? 1 : 0;
	CHECK(kept == 0);
	garden.Change([](VegetationLayer &layer) { layer.Density = 0.0f; });
	garden.Settle();
	CHECK(garden.Trees().empty());
	CHECK(garden.Picture().empty());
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
	const auto trees = garden.Trees();
	const auto picture = garden.Picture();
	REQUIRE(trees.size() > 3);
	REQUIRE(picture.size() > 1);
	for (const std::array<int, 3> &tree : trees)
		CHECK(std::abs(tree[0]) <= 2000);

	// Erasing a corner takes only that corner's plants.
	MaskBrush brush;
	brush.Mask = RED;
	brush.Radius = 5.0f;
	brush.Hardness = 1.0f;
	brush.Mode = MaskBrushMode::Erase;
	const MaskStamp stamp{{-6.0f, 0.0f, -6.0f}, UP};
	REQUIRE(PaintSurfaces(store, brush, {&stamp, 1}).Surfaces == 1);
	garden.Settle();
	const auto after = garden.Picture();
	size_t changed = 0;
	for (const auto &[at, content] : picture) {
		const auto now = after.find(at);
		changed += now == after.end() || now->second != content ? 1 : 0;
	}
	CHECK(changed > 0);
	CHECK(changed < picture.size());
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
	CHECK(garden.Trees().empty());
	CHECK(garden.Picture().empty());
}

// Where a script puts the ground decides where plants stand, without `Refresh`.
// Looking for places on paint is most of what growing a painted wood costs, and it
// stopped the tick for every chunk while the owner's thread did it.
TEST_CASE("paint is read on workers and not by the tick", "[vegetation][streaming][paint]") {
	VegetationLayer layer = Garden::Small();
	layer.Mask = RED;
	Garden garden("vegetation_streaming.paint_on_workers", layer);
	const Entity floor = garden.Block({40.0f, 2.0f, 40.0f}, {0.0f, -1.0f, 0.0f});
	REQUIRE(FillSurface(garden.World, floor, RED, 1.0f, UP).Surfaces == 1);
	using engine::core::FrameGraph;
	const bool recorded = FrameGraph::IsEnabled();
	FrameGraph::SetEnabled(true);
	size_t held = 0, onTick = 0;
	for (int tick = 0; tick < 400; ++tick) {
		FrameGraph::BeginFrame();
		garden.Tick();
		FrameGraph::EndFrame();
		const auto spans = FrameGraph::Spans();
		for (const auto &span : spans) {
			held += span.Name == "hold scatter ground" ? 1 : 0;
			// A tick that waits for trunks lends a hand, and that is a worker's span.
			onTick +=
				span.Name == "scatter mask" && !span.Reported && spans[span.Parent].Name == "vegetation.work"
					? 1
					: 0;
		}
		if (tick > 12 && StatsOf(garden.World, garden.Layer).Waiting == 0) break;
		std::this_thread::sleep_for(std::chrono::microseconds(500));
	}
	FrameGraph::SetEnabled(recorded);
	CHECK(StatsOf(garden.World, garden.Layer).Waiting == 0);
	CHECK(garden.Trees().size() > 3);
	CHECK(held > 0);
	CHECK(onTick == 0);
}

TEST_CASE("plants of a painted mesh leave its box when its shape arrives", "[vegetation][streaming][paint]") {
	VegetationLayer layer = Garden::Small();
	layer.Mask = RED;
	layer.ViewDistance = 48.0f;
	Garden garden("vegetation_streaming.arrives", layer);
	Store &store = garden.World;
	const Name mesh("vegetation_streaming.ramp.amesh");
	const Entity ramp = garden.Block({24.0f, 6.0f, 24.0f}, {0.0f, 3.0f, 0.0f});
	Visual visual = *store.Get<Visual>(ramp);
	visual.Mesh = mesh;
	store.Set(ramp, visual);
	REQUIRE(FillSurface(store, ramp, RED, 1.0f, UP).Surfaces == 1);
	garden.Settle(VegetationRole::Presented);
	const auto above = [&] {
		size_t count = 0;
		for (const Garden::Drawn &plant : garden.Plants(false))
			// The slope goes up from 0 at -X to 6 at +X.
			count += plant.At.Y > (plant.At.X + 12.0f) * 0.25f + 0.5f ? 1 : 0;
		return count;
	};
	REQUIRE(above() > 1);

	CollisionShapes shapes;
	if (const auto *held = CollisionShapesOf(store)) shapes = *held;
	const std::array<Vector3, 6> corners{
		Vector3{-1, 0, -1},
		Vector3{1, 0, -1},
		Vector3{1, 0, 1},
		Vector3{-1, 0, 1},
		Vector3{1, 1, -1},
		Vector3{1, 1, 1}
	};
	const std::array<uint32_t, 24> triangles{0, 1, 2, 0, 2, 3, 0, 3, 5, 0, 5, 4,
											 1, 4, 5, 1, 5, 2, 0, 4, 1, 3, 2, 5};
	BakeCollisionShapes(shapes, mesh, corners, triangles);
	store.SetResource(shapes);
	for (int tick = 0; tick < 30; ++tick)
		garden.Tick(VegetationRole::Presented);
	garden.Settle(VegetationRole::Presented);
	CHECK(garden.Plants(false).size() > 1);
	CHECK(above() == 0);
}

TEST_CASE("plants follow painted ground that a script moves", "[vegetation][streaming][paint][motion]") {
	for (const VegetationRole role : {VegetationRole::Presented, VegetationRole::Colliders}) {
		INFO("role " << static_cast<int>(role));
		const bool drawn = role == VegetationRole::Presented;
		VegetationLayer layer = Garden::Small();
		layer.Mask = RED;
		layer.ViewDistance = 48.0f;
		Garden garden("vegetation_streaming.moved", layer);
		Store &store = garden.World;
		const Entity floor = garden.Block({16.0f, 2.0f, 16.0f}, {-14.0f, -1.0f, 0.0f});
		const Entity rest = garden.Block({12.0f, 2.0f, 12.0f}, {22.0f, -1.0f, 0.0f});
		REQUIRE(FillSurface(store, floor, RED, 1.0f, UP).Surfaces == 1);
		REQUIRE(FillSurface(store, rest, RED, 1.0f, UP).Surfaces == 1);
		garden.Settle(role);

		// How many trunks have their foot on a part.
		const auto on = [&](Entity part) {
			const CFrame frame = store.Get<Transform>(part)->Frame;
			const Vector3 half = store.Get<Bounds>(part)->HalfExtent;
			size_t count = 0;
			for (const auto &[key, trunk] : garden.Rows("VegetationTrunk")) {
				const float height = store.Get<Collider>(trunk)->Extent.Y;
				const Vector3 foot =
					store.Get<Transform>(trunk)->Frame.PointToWorldSpace({0.0f, -height, 0.0f});
				const Vector3 at = frame.PointToObjectSpace(foot);
				count += std::abs(at.X) <= half.X + 0.5f && std::abs(at.Z) <= half.Z + 0.5f &&
								 std::abs(at.Y - half.Y) < 0.8f
							 ? 1
							 : 0;
			}
			return count;
		};
		const auto all = [&] { return garden.Rows("VegetationTrunk"); };
		const auto undisturbed = on(rest);
		REQUIRE(on(floor) > 1);
		REQUIRE(undisturbed > 1);
		CHECK(all().size() == on(floor) + undisturbed);
		const auto standing = all();

		const auto place = [&](const CFrame &frame) {
			Transform moved = *store.Get<Transform>(floor);
			moved.Frame = frame;
			store.Set(floor, moved);
		};
		const auto settled = [&] {
			for (int tick = 0; tick < 30; ++tick)
				garden.Tick(role);
			garden.Settle(role);
			CHECK(on(floor) > 1);
			CHECK(on(rest) == undisturbed);
			CHECK(all().size() == on(floor) + undisturbed);
			if (drawn)
				for (const Garden::Drawn &plant : garden.Plants(false)) {
					const bool stands = std::ranges::any_of(std::array{floor, rest}, [&](Entity part) {
						const Vector3 at = store.Get<Transform>(part)->Frame.PointToObjectSpace(plant.At);
						const Vector3 half = store.Get<Bounds>(part)->HalfExtent;
						return std::abs(at.X) <= half.X + 0.1f && std::abs(at.Z) <= half.Z + 0.1f &&
							   std::abs(at.Y - half.Y) < 0.5f;
					});
					CHECK(stands);
				}
		};

		// Moved, turned, resized. A step leaves the old plants until it rests.
		place(CFrame(Vector3{-14.0f, 5.0f, 9.0f}));
		garden.Tick(role);
		CHECK(all().size() == standing.size());
		settled();
		place(CFrame(Vector3{-14.0f, 5.0f, 9.0f}) * CFrame::Angles(0.0f, 0.6f, 0.0f));
		settled();
		place(CFrame(Vector3{-14.0f, 5.0f, 9.0f}) * CFrame::Angles(0.0f, 0.6f, 0.3f));
		settled();
		Bounds wide = *store.Get<Bounds>(floor);
		wide.HalfExtent = {8.0f, 1.0f, 3.0f};
		store.Set(floor, wide);
		settled();

		// A raft that rocks: its plants go once, and nothing is worked on while it
		// rocks on, also when it is in the same place at every look.
		for (const int period : {112, 16, 61}) {
			INFO("a period of " << period << " ticks");
			const auto rock = [&](int tick) {
				const float turn = 6.2831853f * static_cast<float>(tick) / static_cast<float>(period);
				place(CFrame(Vector3{-14.0f, 5.0f + std::sin(turn), 0.0f}));
				garden.Tick(role);
			};
			int tick = 0;
			for (; tick < 90; ++tick)
				rock(tick);
			for (; tick < 4000 && StatsOf(store, garden.Layer).Waiting > 0; ++tick)
				rock(tick);
			const uint64_t before = NextVegetationEvent(store);
			for (const int end = tick + 300; tick < end; ++tick) {
				rock(tick);
				REQUIRE(StatsOf(store, garden.Layer).Waiting == 0);
			}
			CHECK(NextVegetationEvent(store) == before);
			CHECK(all().size() == undisturbed);
			CHECK(on(rest) == undisturbed);
			// Asked meanwhile, the ground has no plants to pick either.
			CHECK(PlantsNear(store, {-14.0f, 6.0f, 0.0f}, 6.0f, garden.Layer).empty());

			// A viewer who comes by finds nothing left behind where it once was.
			garden.World.Set(garden.Eye, Transform{CFrame(Vector3{300.0f, 2.0f, 0.0f})});
			for (int step = 0; step < 20; ++step)
				rock(tick++);
			garden.World.Set(garden.Eye, Transform{CFrame(Vector3{0.0f, 2.0f, 0.0f})});
			for (int step = 0; step < 5; ++step)
				rock(tick++);
			settled();
		}

		// Moved off and back between two looks, and by hand.
		const auto whole = all().size();
		const CFrame home = store.Get<Transform>(floor)->Frame;
		RefreshVegetation(store, garden.Layer);
		place(home * CFrame(Vector3{0.0f, 9.0f, 0.0f}));
		garden.Tick(role);
		place(home);
		settled();
		CHECK(all().size() == whole);
	}
}

TEST_CASE(
	"paint that changes while a wood is growing leaves a server and its clients the same trunks",
	"[vegetation][streaming][paint]"
) {
	VegetationLayer layer = Garden::Small();
	layer.Mask = RED;
	const auto brush = [](MaskBrushMode mode) {
		MaskBrush made;
		made.Mask = RED;
		made.Radius = 7.0f;
		made.Hardness = 1.0f;
		made.Mode = mode;
		return made;
	};
	const MaskStamp erased{{-6.0f, 0.0f, -6.0f}, UP};
	const MaskStamp added{{9.0f, 0.0f, 9.0f}, UP};
	const MaskStamp start{{-4.0f, 0.0f, 2.0f}, UP};
	const auto floor = [](Garden &garden) { return garden.Block({40.0f, 2.0f, 40.0f}, {0.0f, -1.0f, 0.0f}); };
	const auto trunks = [](Garden &garden) {
		std::map<uint64_t, std::pair<Vector3, Vector3>> out;
		for (const auto &[key, trunk] : garden.Rows("VegetationTrunk"))
			out[key] = {
				garden.World.Get<Transform>(trunk)->Frame.Position, garden.World.Get<Collider>(trunk)->Extent
			};
		return out;
	};

	// One that knew the paint from the start.
	Garden still("vegetation_streaming.still", layer);
	(void)floor(still);
	MaskBrush wide = brush(MaskBrushMode::Paint);
	wide.Radius = 12.0f;
	REQUIRE(PaintSurfaces(still.World, wide, {&start, 1}).Surfaces == 1);
	REQUIRE(PaintSurfaces(still.World, brush(MaskBrushMode::Erase), {&erased, 1}).Surfaces == 1);
	REQUIRE(PaintSurfaces(still.World, brush(MaskBrushMode::Paint), {&added, 1}).Surfaces == 1);
	still.Settle(VegetationRole::Colliders);
	const auto expected = trunks(still);
	REQUIRE(expected.size() > 5);

	// Others that saw it change, with work in flight, on different ticks.
	for (const VegetationRole role : {VegetationRole::Colliders, VegetationRole::Presented})
		for (const int wait : {1, 3, 5, 9}) {
			INFO("strokes " << wait << " ticks apart, role " << static_cast<int>(role));
			Garden moving("vegetation_streaming.moving", layer);
			(void)floor(moving);
			constexpr VegetationBudget LITTLE{.Chunks = 2};
			REQUIRE(PaintSurfaces(moving.World, wide, {&start, 1}).Surfaces == 1);
			for (int tick = 0; tick < wait; ++tick)
				moving.Tick(role, LITTLE);
			REQUIRE(PaintSurfaces(moving.World, brush(MaskBrushMode::Erase), {&erased, 1}).Surfaces == 1);
			for (int tick = 0; tick < wait; ++tick)
				moving.Tick(role, LITTLE);
			REQUIRE(PaintSurfaces(moving.World, brush(MaskBrushMode::Paint), {&added, 1}).Surfaces == 1);
			moving.Settle(role, LITTLE);
			CHECK(trunks(moving) == expected);
		}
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

// Ground that is worked out is asked for by its place in the world, and the plants
// on it are written down from the world's zero, wherever that has gone.
TEST_CASE("plants on generated ground stay on it when the origin moves", "[vegetation][streaming]") {
	RegisterSceneClasses();
	for (const bool smooth : {false, true}) {
		INFO((smooth ? "smooth" : "a grid"));
		Garden garden(smooth ? "vegetation_streaming.moved-smooth" : "vegetation_streaming.moved-grid");
		Store &store = garden.World;
		garden.Hills();
		if (smooth) {
			SmoothTerrain settings = SmoothTerrainSettings(store);
			settings.Smooth = true;
			store.Set(TerrainInstanceOf(store), settings);
		}
		// Every plant by where it is in the world, and how far off the ground.
		const auto look = [&](float &off) {
			const Terrain recipe = TerrainSettings(store);
			const auto height = FindTerrainGenerator(recipe.Generator);
			std::set<std::array<int64_t, 3>> places;
			off = 0.0f;
			for (const bool woody : {true, false})
				for (const Garden::Drawn &plant : garden.Plants(woody)) {
					const auto at = engine::world::WorldPointOf(store, plant.At);
					const double ground = height(recipe.Seed, at.X, at.Z) * recipe.VerticalExtent;
					off = std::max(off, static_cast<float>(std::abs(at.Y - ground)));
					places.insert(
						{std::llround(at.X * 20.0), std::llround(at.Y * 20.0), std::llround(at.Z * 20.0)}
					);
				}
			return places;
		};
		garden.Settle();
		float off = 0.0f;
		const auto before = look(off);
		REQUIRE(before.size() > 500);
		CHECK(off < 1.0f);

		REQUIRE(engine::world::ShiftWorldOrigin(store, {1, 0, -2}));
		garden.Settle();
		const auto after = look(off);
		CHECK(off < 1.0f);
		// A place on the edge between two of the numbers may round to the other.
		size_t missing = 0;
		for (const auto &place : before)
			missing += after.contains(place) ? 0 : 1;
		CHECK(missing < before.size() / 50);
		// Two that stand exactly as close as they may can go either way.
		CHECK(std::abs(static_cast<int>(after.size()) - static_cast<int>(before.size())) <= 5);
	}
}

TEST_CASE("trees gather in the gullies of a hillside and leave its ribs", "[vegetation][streaming]") {
	// A steep hillside with a gully every 128 metres, a rib at zero.
	RegisterTerrainGenerator(Name("vegetation_streaming_test.Furrows"), [](uint64_t, double x, double z) {
		return static_cast<float>((z * 0.45 + 12.0 * std::cos(x * 6.283185307 / 128.0)) / 256.0);
	});
	RegisterSceneClasses();
	VegetationLayer layer = Garden::Small();
	layer.Species = "Beech";
	layer.Temperature = 12.0f;
	layer.TemperatureVariation = layer.MoistureVariation = layer.FertilityVariation = 0.0f;
	layer.Fertility = 0.5f;
	Garden garden("vegetation_streaming.furrows", layer);
	Store &store = garden.World;
	Terrain &recipe = TerrainOf(store);
	recipe.Generator = Name("vegetation_streaming_test.Furrows");
	recipe.Enabled = true;
	for (const bool smooth : {false, true}) {
		INFO("smooth ground " << smooth);
		SmoothTerrain settings = SmoothTerrainSettings(store);
		settings.Smooth = smooth;
		store.Set(TerrainInstanceOf(store), settings);
		const auto trees = [&] {
			std::map<uint64_t, Vector3> found;
			for (float x = -96.0f; x <= 96.0f; x += 64.0f)
				for (float z = -96.0f; z <= 96.0f; z += 64.0f)
					for (const PlantNear &near :
						 PlantsNear(store, {x, z * 0.45f, z}, 60.0f, garden.Layer, false))
						if (near.Plant.Layer == Stratum::Canopy)
							found.emplace(near.Plant.Key, near.Plant.Position);
			return found;
		};
		const auto stand = trees();
		std::array<size_t, 2> grew{};
		for (const auto &[key, at] : stand) {
			const float from = std::abs(at.X) / 64.0f;
			if (from < 0.4f) ++grew[0];
			if (from > 0.6f && from < 1.4f) ++grew[1];
		}
		// Two gullies to one rib, so an even wood has twice as many in them.
		INFO(grew[0] << " trees on the rib, " << grew[1] << " in the gullies");
		CHECK(grew[1] > 100);
		CHECK(grew[1] > grew[0] * 8);

		// A script asks about the same climate the plants had.
		const ClimateSample rib = ClimateAt(store, garden.Layer, {0.0f, 12.0f, 0.0f}, UP);
		const ClimateSample gully = ClimateAt(store, garden.Layer, {64.0f, -12.0f, 0.0f}, UP);
		CHECK(gully.Fertility > rib.Fertility + 0.3f);
		CHECK(gully.Moisture > rib.Moisture + 0.1f);

		// A pit takes the trees in it down and leaves the climate around it alone.
		if (!smooth) continue;
		TerrainEdit pit;
		pit.Kind = TerrainEditKind::Subtract;
		pit.Centre = {64.0, -12.0, 0.0};
		REQUIRE(EditTerrain(store, pit));
		CHECK(ClimateAt(store, garden.Layer, {64.0f, -12.0f, 0.0f}, UP).Fertility == gully.Fertility);
		size_t moved = 0;
		const auto after = trees();
		for (const auto &[key, at] : stand) {
			if (std::hypot(at.X - 64.0f, at.Z) < 24.0f) continue;
			const auto now = after.find(key);
			moved += now == after.end() || (now->second - at).Magnitude() > 0.01f ? 1 : 0;
		}
		CHECK(moved == 0);
	}
}

TEST_CASE("plants go down with smooth ground that is dug and no others move", "[vegetation][streaming]") {
	RegisterSceneClasses();
	Garden garden("vegetation_streaming.dug");
	Store &store = garden.World;
	Terrain &recipe = TerrainOf(store);
	recipe.Generator = Name("Flat");
	recipe.Enabled = true;
	SmoothTerrain settings = SmoothTerrainSettings(store);
	settings.Smooth = true;
	store.Set(TerrainInstanceOf(store), settings);
	garden.Settle();
	const auto count = [&](float low, float high) {
		size_t plants = 0;
		for (const Garden::Drawn &plant : garden.Plants(false))
			plants += plant.At.Y >= low && plant.At.Y < high ? 1 : 0;
		return plants;
	};
	const size_t level = count(-0.5f, 0.5f);
	REQUIRE(level > 200);
	REQUIRE(count(-50.0f, -0.5f) == 0);

	TerrainEdit hole;
	hole.Kind = TerrainEditKind::Subtract;
	hole.Centre = {3.0, 0.0, 2.0};
	REQUIRE(EditTerrain(store, hole));
	garden.Settle();
	const size_t sunk = count(-50.0f, -0.5f);
	CHECK(sunk > 10);
	CHECK(count(-0.5f, 0.5f) + sunk > level * 8 / 10);
	CHECK(count(0.5f, 50.0f) == 0);
	// None hangs where the ground was.
	for (const Garden::Drawn &plant : garden.Plants(false)) {
		TerrainFooting footing;
		REQUIRE(TerrainFootingAt(TerrainSnapshotOf(store), plant.At.X, plant.At.Z, footing));
		CHECK(std::abs(plant.At.Y - footing.Height) < 0.5);
	}
	garden.World.AdvanceTick(1.0f / 60.0f);
	const auto same = garden.Picture();
	garden.Settle();
	CHECK(garden.Picture() == same);
}

TEST_CASE("plants keep off roads and pads and some grass grows on a worn track", "[vegetation][streaming]") {
	RegisterSceneClasses();
	VegetationLayer layer = Garden::Small();
	layer.Density = 2.0f;
	Garden garden("vegetation_streaming.roads", layer);
	Store &store = garden.World;
	Terrain &recipe = TerrainOf(store);
	recipe.Generator = Name("Flat");
	recipe.Enabled = true;
	SmoothTerrain settings = SmoothTerrainSettings(store);
	settings.Smooth = true;
	store.Set(TerrainInstanceOf(store), settings);
	garden.Settle();

	// What grows on the track and on the pad, and the trunks beside the track.
	struct Count {
		size_t Track = 0, Pad = 0, Trees = 0;
	};
	const auto count = [&] {
		Count found;
		for (const Garden::Drawn &plant : garden.Plants(false)) {
			found.Track += std::abs(plant.At.Z) < 1.5 && std::abs(plant.At.X) < 10.0 ? 1 : 0;
			found.Pad += std::abs(plant.At.X) < 3.0 && std::abs(plant.At.Z - 8.0) < 2.0 ? 1 : 0;
		}
		for (const auto &[key, trunk] : garden.Rows("VegetationTrunk"))
			if (const Transform *place = store.Get<Transform>(trunk)) {
				const float half = store.Get<Collider>(trunk)->Extent.Y;
				const Vector3 foot = place->Frame.PointToWorldSpace({0.0f, -half, 0.0f});
				found.Trees += std::abs(foot.Z) < 2.0f ? 1 : 0;
			}
		return found;
	};
	const Count wild = count();
	REQUIRE(wild.Track > 40);
	REQUIRE(wild.Pad > 10);

	const Entity ground = TerrainInstanceOf(store);
	const Entity road = store.CreateInstance(engine::ecs::Classes::Find(Name("TerrainRoad")), "Road");
	TerrainRoad track;
	track.Points = {{-60.0f, 0.0f}, {60.0f, 0.0f}};
	track.Width = 3.0f;
	track.Wear = 1.0f;
	store.Set(road, track);
	store.SetParent(road, ground);
	const Entity pad = store.CreateInstance(engine::ecs::Classes::Find(Name("TerrainPad")), "Pad");
	TerrainPad place;
	place.Position = {0.0f, 0.0f, 8.0f};
	place.Size = {8.0f, 6.0f};
	place.Wear = 0.0f;
	store.Set(pad, place);
	store.SetParent(pad, ground);
	garden.Settle();
	const Count worn = count();
	INFO("track " << wild.Track << " -> " << worn.Track << ", pad " << wild.Pad << " -> " << worn.Pad);
	// A track that is all worn is narrow and has grass along its middle, so near half of it stays.
	CHECK(worn.Track > 0);
	CHECK(worn.Track * 3 < wild.Track * 2);
	CHECK(worn.Pad == 0);
	CHECK(worn.Trees == 0);

	track.Wear = 0.0f;
	store.Set(road, track);
	garden.Settle();
	// A few stand in its uneven edge.
	CHECK(count().Track * 20 < wild.Track);

	// Taken away again, the meadow is as it was.
	store.DestroyInstance(road);
	store.DestroyInstance(pad);
	garden.Settle();
	const Count again = count();
	CHECK(again.Track == wild.Track);
	CHECK(again.Pad == wild.Pad);
}

TEST_CASE("reeds stand in a river and everything else beside it", "[vegetation][streaming]") {
	RegisterSceneClasses();
	VegetationLayer layer = Garden::Small();
	layer.Temperature = 20.0f;
	layer.Moisture = 0.65f;
	layer.LapseRate = 0.65f;
	layer.GroundDistance = 24.0f;
	Garden garden("vegetation_streaming.river", layer);
	Store &store = garden.World;
	Terrain &recipe = TerrainOf(store);
	recipe.Generator = Name("Island");
	recipe.Seed = 7;
	recipe.VerticalExtent = 2400.0f;
	recipe.Enabled = true;
	SmoothTerrain settings = SmoothTerrainSettings(store);
	settings.Smooth = true;
	settings.RiverCatchment = 16.0f;
	store.Set(TerrainInstanceOf(store), settings);
	const TerrainSnapshot ground = TerrainSnapshotOf(store);
	REQUIRE(ground.Rivers != nullptr);
	// A quiet reach in the lowlands, for reeds want level ground.
	const auto points = ground.Rivers->Points();
	size_t at = 1;
	while (at < points.size() && !(points[at].Width > 5.0f && points[at].Y > 30.0f && points[at].Y < 300.0f &&
								   std::abs(points[at - 1].Y - points[at].Y) < 0.1f))
		++at;
	REQUIRE(at < points.size());
	store.Set(garden.Eye, Transform{CFrame(Vector3{points[at].X, points[at].Y + 2.0f, points[at].Z})});
	garden.Settle();

	// All plants, and those of them that stand in the water.
	const auto census = [&]() {
		std::pair<size_t, size_t> count;
		for (const bool woody : {false, true})
			for (const Garden::Drawn &plant : garden.Plants(woody)) {
				RiverShore shore;
				++count.first;
				if (ground.Rivers->ShoreAt(plant.At.X, plant.At.Z, shore) && shore.Away < 0.0f)
					++count.second;
			}
		return count;
	};
	const auto [plants, drowned] = census();
	CHECK(plants > 200);
	CHECK(drowned == 0);
	garden.Change([](VegetationLayer &row) { row.Species = "Bulrush"; });
	garden.Settle();
	const auto [reeds, standing] = census();
	INFO(reeds << " reeds, " << standing << " of them in the water");
	CHECK(standing > 10);

	// None in the water that goes over an edge, and some in the calm water by the same fall.
	size_t calm = 0, falling = 0, looked = 0;
	for (size_t lip = 1; lip + 1 < points.size() && calm == 0 && looked < 4; ++lip) {
		const auto way = [&](size_t from) {
			return std::hypot(points[from + 1].X - points[from].X, points[from + 1].Z - points[from].Z);
		};
		if (!(points[lip].Width > 3.0f && points[lip].Y < 600.0f &&
			  points[lip].Y - points[lip + 1].Y > 4.0f && way(lip) < 3.0f &&
			  points[lip - 1].Y - points[lip].Y < 0.03f * way(lip - 1)))
			continue;
		++looked;
		store.Set(garden.Eye, Transform{CFrame(Vector3{points[lip].X, points[lip].Y + 2.0f, points[lip].Z})});
		garden.Settle();
		for (const Garden::Drawn &plant : garden.Plants(false)) {
			RiverShore shore;
			if (!ground.Rivers->ShoreAt(plant.At.X, plant.At.Z, shore) || shore.Away >= 0.0f) continue;
			++(shore.Falls ? falling : calm);
		}
	}
	INFO(looked << " falls, " << calm << " reeds in calm water by them");
	CHECK(falling == 0);
	CHECK(calm > 0);
}

// Studio draws the server it plays in a panel with a camera of its own, which is no part of the
// world. Trunks round that camera would let the picture decide what a body bumps into.
TEST_CASE(
	"plants are drawn round who watches a server and trunks stand round who is in it",
	"[vegetation][streaming]"
) {
	Garden garden("vegetation_streaming.watched");
	Store &store = garden.World;
	garden.Hills();
	garden.Settle(VegetationRole::Colliders);
	const auto alone = garden.Rows("VegetationTrunk");
	REQUIRE(alone.size() > 3);

	// Nobody watches.
	SetVegetationOnlookers(store, {});
	garden.Settle();
	CHECK(garden.Plants(true).empty());
	CHECK(StatsOf(store, garden.Layer).Fields == 0);

	const Vector3 eye{150.0f, 2.0f, -90.0f};
	SetVegetationOnlookers(store, {{eye}});
	garden.Settle();
	size_t trees = 0;
	for (const auto &tree : garden.Plants(true)) {
		const Vector3 away = tree.At - eye;
		if (std::hypot(away.X, away.Z) < 60.0f) ++trees;
	}
	CHECK(trees > 3);
	CHECK_FALSE(garden.Plants(false).empty());
	for (const auto &blade : garden.Plants(false))
		CHECK(std::hypot(blade.At.X - eye.X, blade.At.Z - eye.Z) < 60.0f);
	const auto watched = garden.Rows("VegetationTrunk");
	CHECK(
		std::ranges::equal(
			watched,
			alone,
			{},
			[](const auto &row) { return row.first; },
			[](const auto &row) { return row.first; }
		)
	);

	// The panel is closed.
	SetVegetationOnlookers(store, {});
	garden.Settle();
	CHECK(garden.Plants(true).empty());
	CHECK(garden.Plants(false).empty());
	CHECK(garden.Rows("VegetationTrunk").size() == alone.size());
}

TEST_CASE("what a foliage field cannot hold is left out and counted", "[vegetation][streaming][limits]") {
	const Name kind("vegetation_streaming_test.Kind");
	const auto row = [](size_t count) {
		std::vector<FoliageInstance> plants(count);
		for (size_t index = 0; index < count; ++index)
			plants[index].Position.X = static_cast<float>(index) * 0.001f;
		return plants;
	};
	// A batch is cut where it is full, and no plant is lost.
	std::vector<FoliageBatch> batches;
	AppendBatches(kind, row(MAX_FOLIAGE_BATCH_INSTANCES), {}, 1.0f, batches);
	REQUIRE(batches.size() == 1);
	batches.clear();
	AppendBatches(kind, row(MAX_FOLIAGE_BATCH_INSTANCES * 2 + 5), {}, 1.0f, batches);
	REQUIRE(batches.size() == 3);
	CHECK(batches[0].Count() == MAX_FOLIAGE_BATCH_INSTANCES);
	CHECK(batches[2].Count() == 5);
	// Cleared plants leave no hole and no empty batch.
	batches.clear();
	const VegetationClearing all{{0.0f, 0.0f, 0.0f}, 100.0f};
	AppendBatches(kind, row(50), {&all, 1}, 1.0f, batches);
	CHECK(batches.empty());
	// Numbers no field takes are not passed on, and harder wind stops at its room.
	std::vector<FoliageInstance> broken = row(1);
	broken[0].Scale = std::nanf("");
	AppendBatches(kind, broken, {}, 1.0f, batches);
	CHECK(batches.empty());
	AppendBatches(kind, row(1), {}, 1000.0f, batches);
	CHECK(batches.at(0).Instances->at(0).WindWeight == 65535);

	// More batches than a field takes: the first ones stay.
	const FoliageBatch single = batches[0];
	batches.assign(MAX_FOLIAGE_BATCHES, single);
	CHECK(FitField(batches) == 0);
	CHECK(batches.size() == MAX_FOLIAGE_BATCHES);
	batches.assign(MAX_FOLIAGE_BATCHES + 3, single);
	CHECK(FitField(batches) == 3);
	CHECK(batches.size() == MAX_FOLIAGE_BATCHES);
	// More plants.
	batches.clear();
	AppendBatches(kind, row(MAX_FOLIAGE_BATCH_INSTANCES), {}, 1.0f, batches);
	const FoliageBatch full = batches[0];
	batches.assign(MAX_FOLIAGE_INSTANCES / MAX_FOLIAGE_BATCH_INSTANCES, full);
	CHECK(FitField(batches) == 0);
	batches.push_back(single);
	CHECK(FitField(batches) == 1);

	// What fits, a field takes.
	Garden garden("vegetation_streaming.limits");
	Store &store = garden.World;
	const Entity field = store.CreateInstance(FoliageFieldClass());
	CHECK(SetFoliageBatches(store, field, batches));
	batches.push_back(single);
	CHECK_FALSE(SetFoliageBatches(store, field, batches));
	store.DestroyInstance(field);

	// A world with one field left draws the nearest region and says what it did not.
	garden.Hills();
	VegetationBudget tight = AMPLE;
	tight.Fields = 1;
	garden.Settle(VegetationRole::Presented, tight);
	const VegetationStats few = StatsOf(store, garden.Layer);
	CHECK(few.Fields == 1);
	CHECK(few.Undrawn > 0);
	CHECK(
		garden.Plants(true).size() + garden.Plants(false).size() + few.Undrawn == few.Trees + few.GroundPlants
	);
	CHECK(garden.Rows("VegetationTrunk").size() == few.Trees);
	garden.Tick();
	const VegetationStats most = StatsOf(store, garden.Layer);
	CHECK(most.Undrawn == 0);
	CHECK(most.Fields > 1);
	CHECK(garden.Plants(true).size() == most.Trees);
	// And a layer that goes gives all of them back.
	store.DestroyInstance(garden.Layer);
	garden.Tick();
	CHECK(store.CountMatching<FoliageField>() == 0);
}

TEST_CASE("worlds that stand the same wood hold its plants once", "[vegetation][streaming][share]") {
	Garden first("vegetation_streaming.share-first"), second("vegetation_streaming.share-second");
	first.Hills();
	second.Hills();
	// Tick by tick, so that one asks for what the other still grows.
	for (int tick = 0; tick < 4000; ++tick) {
		first.Tick();
		second.Tick();
		if (tick > 12 && StatsOf(first.World, first.Layer).Waiting == 0 &&
			StatsOf(second.World, second.Layer).Waiting == 0)
			break;
		std::this_thread::sleep_for(std::chrono::microseconds(200));
	}
	const auto meshes = [](Garden &garden) {
		std::map<uint64_t, std::pair<Entity, const EditableMesh *>> out;
		garden.World.Each<const EditableMesh>([&](Entity entity, const EditableMesh &mesh) {
			// Not the triangle a pooled mesh holds.
			if (mesh.Indices.size() > 3) out[mesh.Signature] = {entity, &mesh};
		});
		return out;
	};
	const auto held = meshes(first), others = meshes(second);
	REQUIRE(held.size() > 8);
	REQUIRE(held.size() == others.size());
	for (const auto &[signature, row] : held) {
		REQUIRE(others.contains(signature));
		CHECK(row.second->Positions.SharesWith(others.at(signature).second->Positions));
		CHECK(row.second->Indices.SharesWith(others.at(signature).second->Indices));
	}

	// The wood of one world goes, and the other keeps its plants.
	const auto picture = second.Picture();
	CHECK(first.Picture() == picture);
	first.Change([](VegetationLayer &layer) { layer.Enabled = false; });
	first.Tick();
	CHECK(first.Picture().empty());
	CHECK(second.Picture() == picture);
	for (const auto &[signature, row] : meshes(second))
		CHECK(row.second->Positions.size() > 3);
	// Grown again it is the same one.
	first.Change([](VegetationLayer &layer) { layer.Enabled = true; });
	first.Settle();
	CHECK(first.Picture() == picture);
	const auto again = meshes(first);
	for (const auto &[signature, row] : meshes(second))
		CHECK(again.at(signature).second->Positions.SharesWith(row.second->Positions));
}

// Trees alone, at the distances and the budget a layer has when nobody sets them. All of them are drawn
// from far tiles then, so without those the wood is bare trunks. Flat worlds keep their trees whatever
// else learns to grow them, which the count holds.
TEST_CASE("a wood with nothing below its trees draws every one of them", "[vegetation][streaming][far]") {
	VegetationLayer layer = Garden::Small();
	layer.Species = "Birch";
	layer.GroundDistance = 0.0f;
	layer.FarDistance = VegetationLayer{}.FarDistance;
	Garden garden("vegetation_streaming.trees-alone", layer);
	garden.Hills();
	garden.World.Set(garden.Eye, Transform{CFrame(Vector3{200.0f, 10.0f, 40.0f})});
	garden.Settle(VegetationRole::Presented, {});
	const VegetationStats stats = StatsOf(garden.World, garden.Layer);
	CHECK(stats.Tiles > 200);
	CHECK(stats.NearestMissing == 0.0f);
	CHECK(stats.Undrawn == 0);
	CHECK(stats.GroundPlants == 0);
	CHECK(stats.Trees == 89273);
	CHECK(garden.Plants(true).size() == stats.Trees);
	// Every trunk one can touch has its tree.
	const std::set<std::array<int, 3>> trees = garden.Trees();
	const auto trunks = garden.Rows("VegetationTrunk");
	REQUIRE(trunks.size() > 5);
	size_t bare = 0;
	for (const auto &[key, trunk] : trunks) {
		const Vector3 at = garden.World.Get<Transform>(trunk)->Frame.Position;
		bare += std::ranges::any_of(
					trees,
					[&](const std::array<int, 3> &tree) {
						return std::hypot(tree[0] * 0.01f - at.X, tree[2] * 0.01f - at.Z) < 2.0f;
					}
				)
					? 0
					: 1;
	}
	CHECK(bare == 0);
}

TEST_CASE("a replica grows a layer it may not write", "[vegetation][streaming]") {
	Garden garden("vegetation_streaming.replica");
	garden.Hills();
	garden.World.SetAdoptOnly(true);
	garden.Settle();
	const VegetationStats stats = StatsOf(garden.World, garden.Layer);
	CHECK(stats.Undrawn == 0);
	CHECK(stats.Trees > 5);
	CHECK(garden.Plants(true).size() == stats.Trees);
	CHECK(garden.Plants(false).size() == stats.GroundPlants);
}

TEST_CASE("chunks past the paint hold up none that grow something", "[vegetation][streaming][paint]") {
	VegetationLayer layer = Garden::Small();
	layer.Mask = RED;
	layer.ViewDistance = 200.0f;
	Garden garden("vegetation_streaming.bare", layer);
	const Entity floor = garden.Block({30.0f, 2.0f, 30.0f}, {120.0f, -1.0f, 0.0f});
	REQUIRE(FillSurface(garden.World, floor, RED, 1.0f, UP).Surfaces == 1);
	// One chunk a tick would take some four hundred ticks to look at them all.
	const uint64_t from = garden.World.Time().Tick;
	garden.Settle(VegetationRole::Presented, {.Chunks = 1, .Individuals = 64, .Plants = 1u << 24});
	CHECK(StatsOf(garden.World, garden.Layer).Chunks > 300);
	CHECK(StatsOf(garden.World, garden.Layer).Trees > 3);
	CHECK(garden.World.Time().Tick - from < 200);
}

// Trees a kilometre away stand on ground that is read at far fewer places. They must be the
// same trees, and where it was dug nobody may see one in the air.
TEST_CASE("sites far off are the near ones within a metre", "[vegetation][sites]") {
	Garden garden("vegetation_streaming.coarse");
	Store &store = garden.World;
	Terrain &recipe = TerrainOf(store);
	recipe.Generator = Name("Hills");
	recipe.VerticalExtent = 60.0f;
	recipe.Enabled = true;
	SmoothTerrain settings = SmoothTerrainSettings(store);
	settings.Smooth = true;
	store.Set(TerrainInstanceOf(store), settings);
	const std::vector<SpeciesRecipe> species{*FindBuiltInSpecies("Birch")};
	const auto demands = DemandOf(species, 1.0f, false);
	const PlacementArea area{{-64.0f, -64.0f}, {64.0f, 64.0f}};
	const Vector3 pit{10.0f, 0.0f, -20.0f};
	const auto compare = [&](bool dug) {
		const GeneratedGround ground = GroundOf(store);
		const auto fine = GatherGenerated(ground, {}, area, demands, 9, false)[0];
		const auto coarse = GatherGenerated(ground, {}, area, demands, 9, false, nullptr, true)[0];
		REQUIRE(fine.size() > 500);
		REQUIRE(coarse.size() == fine.size());
		size_t moved = 0;
		for (size_t index = 0; index < fine.size(); ++index) {
			const PlantSite &near = fine[index], &far = coarse[index];
			CHECK(far.Key == near.Key);
			CHECK(std::abs(far.Position.Y - near.Position.Y) < 1.0f);
			CHECK(far.Normal.Dot(near.Normal) > 0.9f);
			const float across = std::hypot(near.Position.X - pit.X, near.Position.Z - pit.Z);
			if (dug && across < 4.0f) CHECK(far.Position.Y == near.Position.Y);
			moved += far.Position.Y == near.Position.Y ? 0 : 1;
		}
		CHECK(moved > fine.size() / 2);
	};
	compare(false);
	TerrainFooting footing;
	REQUIRE(TerrainFootingAt(TerrainSnapshotOf(store), pit.X, pit.Z, footing));
	TerrainEdit hole;
	hole.Kind = TerrainEditKind::Subtract;
	hole.Centre = {pit.X, footing.Height, pit.Z};
	hole.Extent = {8.0f, 8.0f, 8.0f};
	REQUIRE(EditTerrain(store, hole));
	compare(true);
}

TEST_CASE("chunks share the sites of their woods and find the same ones", "[vegetation][sites]") {
	Garden garden("vegetation_streaming.shared");
	garden.Hills();
	const Entity floor = garden.Block({90.0f, 2.0f, 70.0f}, {-7.0f, -1.0f, 5.0f});
	REQUIRE(FillSurface(garden.World, floor, RED, 0.8f, UP).Surfaces == 1);
	const auto painted = HoldScatterGround(garden.World, RED);
	const GeneratedGround generated = GroundOf(garden.World);
	const std::vector<SpeciesRecipe> species{
		*FindBuiltInSpecies("Birch"), *FindBuiltInSpecies("Hazel"), *FindBuiltInSpecies("Daisy")
	};
	const auto demands = DemandOf(species, 1.0f);
	const auto sorted = [](GatheredSites sites) {
		for (std::vector<PlantSite> &stratum : sites)
			std::ranges::sort(stratum, {}, &PlantSite::Key);
		return HashSites(sites, true);
	};
	for (const engine::world::WorldPoint zero : {engine::world::WorldPoint{}, {1000.25, 3.0, -77.5}}) {
		SharedSites onPaint({}), onHills(zero);
		size_t found = 0;
		for (int z = -2; z < 2; ++z)
			for (int x = -2; x < 2; ++x) {
				const PlacementArea area{
					{static_cast<float>(x) * CHUNK_EXTENT, static_cast<float>(z) * CHUNK_EXTENT},
					{static_cast<float>(x + 1) * CHUNK_EXTENT, static_cast<float>(z + 1) * CHUNK_EXTENT}
				};
				const GatheredSites alone = GatherPainted(*painted, area, demands, 5, true);
				found += alone[0].size() + alone[1].size();
				CHECK(sorted(alone) == sorted(GatherPainted(*painted, area, demands, 5, true, {}, &onPaint)));
				CHECK(
					sorted(GatherGenerated(generated, zero, area, demands, 5, true)) ==
					sorted(GatherGenerated(generated, zero, area, demands, 5, true, &onHills))
				);
			}
		CHECK(found > 1000);
	}

	// Two chunks side by side want nearly the same trees, and each square is gathered once.
	SharedSites shared({});
	std::map<std::pair<float, float>, int> gathered;
	std::vector<PlantSite> out;
	const auto fill = [&](const PlacementArea &square, std::vector<PlantSite> &) {
		++gathered[{square.Minimum.X, square.Minimum.Y}];
	};
	const PlacementArea chunk{{0.0f, 0.0f}, {CHUNK_EXTENT, CHUNK_EXTENT}};
	shared.Append(0, chunk.Grown(20.0f), 2.5f, fill, out);
	const size_t first = gathered.size();
	shared.Append(0, chunk.Grown(20.0f), 2.5f, fill, out);
	CHECK(gathered.size() == first);
	for (const auto &[corner, times] : gathered)
		CHECK(times == 1);
}

namespace {
	// One drawn plant, all of it, where it stands in the world.
	using Whole = std::pair<std::array<int64_t, 3>, uint64_t>;
	Whole WholeOf(const Store &store, const Garden::Drawn &plant) {
		const auto at = engine::world::WorldPointOf(store, plant.At);
		FoliageInstance look = plant.Plant;
		look.Position = {};
		uint64_t content = 0;
		for (const std::byte byte : PackFoliageInstances({&look, 1}))
			content = content * 1099511628211u + static_cast<uint64_t>(byte) + 1;
		return {{std::llround(at.X * 20.0), std::llround(at.Y * 20.0), std::llround(at.Z * 20.0)}, content};
	}
	// Spruces, told from hazels by how little light their needles let through.
	bool IsSpruce(const FoliageSpecies &kind) {
		return kind.Translucency == FindBuiltInSpecies("Spruce")->Translucency;
	}
	std::multiset<Whole> SprucesOf(Garden &garden) {
		std::multiset<Whole> out;
		for (const Garden::Drawn &plant : garden.Plants(true))
			if (IsSpruce(plant.Kind)) out.insert(WholeOf(garden.World, plant));
		return out;
	}
}

// A layer that reaches far draws its trees from large squares and the rest from
// small ones. Nobody may be able to tell: it is the wood that chunks would draw.
TEST_CASE("far trees are the trees chunks would grow, each drawn once", "[vegetation][streaming][far]") {
	constexpr float FAR_AWAY = 160.0f;
	constexpr float NEAR_BY = 64.0f;
	VegetationLayer layer = Garden::Small();
	layer.Species = "Spruce, Hazel, Meadow Grass";
	layer.Temperature = 8.0f;
	layer.GroundDistance = 8.0f;
	layer.ViewDistance = FAR_AWAY;
	Garden chunks("vegetation_streaming.far-chunks", layer);
	chunks.Hills();
	chunks.Settle();
	CHECK(StatsOf(chunks.World, chunks.Layer).Tiles == 0);

	layer.ViewDistance = NEAR_BY;
	layer.FarDistance = FAR_AWAY;
	Garden garden("vegetation_streaming.far", layer);
	Store &store = garden.World;
	garden.Hills();
	garden.Settle();
	const auto settle = [&] {
		garden.Settle();
		// The chunks give their trees up a tick after the tiles have them.
		for (int tick = 0; tick < 4; ++tick)
			garden.Tick();
	};
	settle();
	const VegetationStats stats = StatsOf(store, garden.Layer);
	CHECK(stats.Tiles >= 4);
	CHECK(stats.Undrawn == 0);
	CHECK(stats.MeanTileMilliseconds > 0.0);
	CHECK(stats.Trees == garden.Plants(true).size());

	const std::multiset<Whole> expected = SprucesOf(chunks);
	const std::multiset<Whole> trees = SprucesOf(garden);
	REQUIRE(expected.size() > 100);
	size_t missing = 0;
	for (const Whole &tree : expected)
		missing += trees.count(tree) == 1 ? 0 : 1;
	CHECK(missing == 0);
	CHECK(std::set<Whole>(trees.begin(), trees.end()).size() == trees.size());
	// Shrubs stay near, and a tree is gone where the ring ends.
	size_t shrubs = 0;
	for (const Garden::Drawn &plant : garden.Plants(true)) {
		const bool tree = IsSpruce(plant.Kind);
		CHECK(plant.Kind.CullDistance * plant.Plant.Scale <= (tree ? FAR_AWAY : NEAR_BY) * 1.001f);
		shrubs += tree ? 0 : 1;
	}
	CHECK(shrubs > 0);
	// What one collides with did not change.
	const auto solid = chunks.Rows("VegetationTrunk");
	CHECK(garden.Rows("VegetationTrunk").size() == solid.size());

	// Ticks in which one of these trees is not drawn.
	const auto gapsIn = [&](const std::set<Whole> &wanted) {
		size_t gaps = 0;
		for (int tick = 0; tick < 200; ++tick) {
			garden.Tick();
			const std::multiset<Whole> now = SprucesOf(garden);
			gaps +=
				std::ranges::all_of(wanted, [&](const Whole &tree) { return now.contains(tree); }) ? 0 : 1;
			std::this_thread::sleep_for(std::chrono::microseconds(200));
		}
		return gaps;
	};
	// Walking makes no gap, in any tick, where both places see the wood.
	std::set<Whole> both;
	for (const Garden::Drawn &plant : garden.Plants(true))
		if (IsSpruce(plant.Kind) && plant.At.X > -80.0f && plant.At.X < 160.0f &&
			std::abs(plant.At.Z) < 80.0f)
			both.insert(WholeOf(store, plant));
	REQUIRE(both.size() > 40);
	store.Set(garden.Eye, Transform{CFrame(Vector3{80.0f, 2.0f, 0.0f})});
	CHECK(gapsIn(both) == 0);

	// A clearing takes far trees too, and they come back as they were.
	settle();
	const std::multiset<Whole> whole = SprucesOf(garden);
	const Vector3 bare{80.0f, 0.0f, 100.0f};
	REQUIRE(ClearVegetation(store, garden.Layer, bare, 40.0f));
	settle();
	CHECK(SprucesOf(garden).size() < whole.size());
	for (const Garden::Drawn &plant : garden.Plants(true))
		CHECK((plant.At - bare).Magnitude() > 40.0f);
	REQUIRE(RestoreVegetation(store, garden.Layer) == 1);
	settle();
	CHECK(SprucesOf(garden) == whole);

	// Moving the world's zero places none of them again.
	const auto held = [&] {
		std::set<const void *> out;
		store.Each<const FoliageField, const VegetationRow>(
			[&](Entity entity, const FoliageField &field, const VegetationRow &) {
				for (const FoliageBatch &batch : field.Batches)
					if (const auto *kind = FindFoliageSpecies(store, entity, batch.Species);
						kind != nullptr && IsSpruce(*kind))
						out.insert(batch.Instances.get());
			}
		);
		return out;
	};
	const auto before = held();
	REQUIRE(engine::world::ShiftWorldOrigin(store, {1, 0, -2}));
	settle();
	CHECK(held() == before);
	CHECK(SprucesOf(garden).size() == whole.size());

	// Without a far distance the chunks have their trees back and no others stand.
	garden.Change([](VegetationLayer &changed) { changed.FarDistance = 0.0f; });
	settle();
	CHECK(StatsOf(store, garden.Layer).Tiles == 0);
	const Vector3 eye = store.Get<Transform>(garden.Eye)->Frame.Position;
	const auto near = garden.Plants(true);
	CHECK(near.size() > shrubs);
	for (const Garden::Drawn &plant : near)
		CHECK(std::hypot(plant.At.X - eye.X, plant.At.Z - eye.Z) < NEAR_BY + 64.0f);
	// Asked for again, the chunks keep theirs until the tiles have them.
	const std::multiset<Whole> own = SprucesOf(garden);
	REQUIRE(own.size() > 20);
	garden.Change([](VegetationLayer &changed) { changed.FarDistance = FAR_AWAY; });
	CHECK(gapsIn({own.begin(), own.end()}) == 0);
	CHECK(StatsOf(store, garden.Layer).Tiles > 0);

	// A server has no picture.
	Garden server("vegetation_streaming.far-server", layer);
	server.Hills();
	server.Settle(VegetationRole::Colliders);
	CHECK(StatsOf(server.World, server.Layer).Tiles == 0);
	CHECK(StatsOf(server.World, server.Layer).Fields == 0);
}

// Paint reached no further than the chunks, so a painted wood was gone where its small trees
// ended, less than half of `ViewDistance` away.
TEST_CASE("a painted wood has its far trees too", "[vegetation][streaming][far][paint]") {
	constexpr float FAR_AWAY = 160.0f;
	VegetationLayer layer = Garden::Small();
	layer.Mask = RED;
	layer.Species = "Spruce, Hazel, Meadow Grass";
	layer.Temperature = 8.0f;
	layer.GroundDistance = 8.0f;
	const auto grow = [&](Garden &garden) {
		const Entity floor = garden.Block({96.0f, 2.0f, 90.0f}, {60.0f, -1.0f, 5.0f});
		REQUIRE(FillSurface(garden.World, floor, RED, 1.0f, UP).Surfaces == 1);
		garden.Settle();
		for (int tick = 0; tick < 4; ++tick)
			garden.Tick();
	};
	layer.ViewDistance = FAR_AWAY;
	Garden chunks("vegetation_streaming.far-paint-chunks", layer);
	grow(chunks);
	layer.ViewDistance = 32.0f;
	layer.FarDistance = FAR_AWAY;
	Garden garden("vegetation_streaming.far-paint", layer);
	grow(garden);
	const std::multiset<Whole> trees = SprucesOf(garden);
	REQUIRE(trees.size() > 100);
	CHECK(trees == SprucesOf(chunks));
	const VegetationStats stats = StatsOf(garden.World, garden.Layer);
	CHECK(stats.Tiles > 4);
	// Squares without paint are no work.
	CHECK(stats.TilesPlaced < stats.Tiles);
	CHECK(stats.TilesPlaced > 0);

	// A stroke far away takes the trees under it and no others.
	MaskBrush brush;
	brush.Mask = RED;
	brush.Radius = 10.0f;
	brush.Hardness = 1.0f;
	brush.Mode = MaskBrushMode::Erase;
	const MaskStamp stamp{{90.0f, 0.0f, 5.0f}, UP};
	REQUIRE(PaintSurfaces(garden.World, brush, {&stamp, 1}).Surfaces == 1);
	garden.Settle();
	for (int tick = 0; tick < 4; ++tick)
		garden.Tick();
	const std::multiset<Whole> left = SprucesOf(garden);
	CHECK(left.size() < trees.size());
	CHECK(left.size() > trees.size() / 2);
	for (const Garden::Drawn &plant : garden.Plants(true))
		CHECK(std::hypot(plant.At.X - 90.0f, plant.At.Z - 5.0f) > 8.0f);
}

// Nobody who makes a layer and steps back may find bare ground.
TEST_CASE(
	"a layer left as it comes keeps its trees in sight past its view distance",
	"[vegetation][streaming][far][paint]"
) {
	VegetationLayer layer;
	layer.Mask = RED;
	layer.Species = "Spruce, Hazel, Meadow Grass";
	layer.Temperature = 8.0f;
	Garden garden("vegetation_streaming.far-default", layer);
	// All of the wood is further off than chunks grow.
	const float away = layer.ViewDistance * 2.0f;
	const Entity floor = garden.Block({64.0f, 2.0f, 64.0f}, {away, -1.0f, 0.0f});
	REQUIRE(FillSurface(garden.World, floor, RED, 1.0f, UP).Surfaces == 1);
	const auto settle = [&] {
		garden.Settle();
		for (int tick = 0; tick < 4; ++tick)
			garden.Tick();
	};
	settle();
	size_t seen = 0, trees = 0;
	for (const Garden::Drawn &plant : garden.Plants(true)) {
		REQUIRE(IsSpruce(plant.Kind));
		trees++;
		seen += plant.Kind.CullDistance * plant.Plant.Scale > std::hypot(plant.At.X, plant.At.Z) ? 1 : 0;
	}
	CHECK(trees > 40);
	// The smallest end first.
	CHECK(seen * 10 > trees * 9);
	// Nothing to run into grows out there.
	CHECK(garden.Rows("VegetationTrunk").empty());

	garden.Change([](VegetationLayer &changed) { changed.FarDistance = 0.0f; });
	settle();
	CHECK(garden.Plants(true).empty());
}

TEST_CASE("the trees of every climate are seen from far off", "[vegetation][streaming][far][paint]") {
	struct Place {
		const char *Biome;
		float Temperature, Moisture;
	};
	constexpr float VIEW = 32.0f;
	constexpr float FAR_AWAY = 300.0f;
	for (const Place &place : std::initializer_list<Place>{
			 {"Boreal Forest", 2.0f, 0.5f},
			 {"Desert", 28.0f, 0.08f},
			 {"Savanna", 27.0f, 0.25f},
			 {"Temperate Forest", 12.0f, 0.55f},
			 {"Tropical Shore", 27.0f, 0.7f},
			 {"Wetland", 13.0f, 0.88f}
		 }) {
		VegetationLayer layer = Garden::Small();
		layer.Species.clear();
		for (const std::string_view name : FindBiome(place.Biome)->Species)
			if (FindBuiltInSpecies(name)->Layer == Stratum::Canopy)
				layer.Species += (layer.Species.empty() ? "" : ", ") + std::string(name);
		layer.Temperature = place.Temperature;
		layer.Moisture = place.Moisture;
		layer.FertilityVariation = 0.0f;
		layer.Density = 2.0f;
		layer.ViewDistance = VIEW;
		layer.FarDistance = FAR_AWAY;
		Garden hills("vegetation_streaming.climate-hills", layer);
		hills.Hills();
		layer.Mask = RED;
		Garden painted("vegetation_streaming.climate-paint", layer);
		const Entity floor = painted.Block({70.0f, 2.0f, 70.0f}, {100.0f, -1.0f, 0.0f});
		REQUIRE(FillSurface(painted.World, floor, RED, 1.0f, UP).Surfaces == 1);
		// One after the other, so that the second finds its individuals grown.
		for (Garden *garden : {&painted, &hills}) {
			INFO(place.Biome << (garden == &painted ? " on paint" : " on generated ground"));
			garden->Settle();
			for (int tick = 0; tick < 4; ++tick)
				garden->Tick();
			size_t far = 0, gone = 0;
			for (const Garden::Drawn &tree : garden->Plants(true)) {
				const float away = std::hypot(tree.At.X, tree.At.Z);
				// The smallest trees end first, at 0.45 of the way.
				if (away < VIEW * 2.0f || away > FAR_AWAY * 0.44f) continue;
				++far;
				gone += tree.Kind.CullDistance * tree.Plant.Scale > away ? 0 : 1;
			}
			CHECK(far > 5);
			CHECK(gone == 0);
		}
	}
}

TEST_CASE("chunks are looked over only when a viewer moved", "[vegetation][streaming][survey]") {
	VegetationLayer layer = Garden::Small();
	layer.Species = "Spruce";
	layer.Temperature = 8.0f;
	layer.ViewDistance = 130.0f;
	layer.FarDistance = 200.0f;
	Garden garden("vegetation_streaming.survey", layer);
	garden.Hills();
	garden.Settle();
	for (int tick = 0; tick < 140; ++tick)
		garden.Tick();
	using engine::core::FrameGraph;
	const bool recorded = FrameGraph::IsEnabled();
	FrameGraph::SetEnabled(true);
	std::map<std::string, int> spans;
	const auto tickAt = [&](float x) {
		garden.World.Set(garden.Eye, Transform{CFrame(Vector3{x, 2.0f, 0.0f})});
		FrameGraph::BeginFrame();
		garden.Tick();
		FrameGraph::EndFrame();
		spans.clear();
		for (const auto &span : FrameGraph::Spans())
			++spans[std::string(span.Name)];
	};
	for (int tick = 0; tick < 5; ++tick) {
		tickAt(0.0f);
		CHECK(spans["vegetation"] == 1);
		for (const char *idle :
			 {"vegetation.survey",
			  "vegetation.survey-near",
			  "vegetation.survey-far",
			  "vegetation.work",
			  "vegetation.fields",
			  "vegetation.wait"})
			CHECK(spans[idle] == 0);
	}
	// A step measures what is near, and only a longer way looks for new chunks.
	tickAt(1.5f);
	CHECK(spans["vegetation.survey-near"] == 1);
	CHECK(spans["vegetation.survey"] == 0);
	tickAt(4.0f);
	CHECK(spans["vegetation.survey"] == 1);
	CHECK(spans["vegetation.survey-near"] == 0);
	tickAt(4.0f);
	CHECK(spans["vegetation.survey"] + spans["vegetation.survey-near"] == 0);
	FrameGraph::SetEnabled(recorded);

	// The steps end at the wood that grows there at once.
	for (int step = 0; step < 40; ++step) {
		garden.World.Set(
			garden.Eye, Transform{CFrame(Vector3{4.0f + static_cast<float>(step) * 0.9f, 2.0f, 0.0f})}
		);
		garden.Tick();
	}
	garden.World.Set(garden.Eye, Transform{CFrame(Vector3{60.0f, 2.0f, 0.0f})});
	garden.Settle();
	Garden fresh("vegetation_streaming.surveyed", layer);
	fresh.Hills();
	fresh.World.Set(fresh.Eye, *garden.World.Get<Transform>(garden.Eye));
	fresh.Settle();
	const auto stood = garden.Rows("VegetationTrunk");
	for (const auto &[key, trunk] : fresh.Rows("VegetationTrunk"))
		CHECK(stood.contains(key));

	// Who goes fast has chunks ahead that one who stands there has not.
	Garden flight("vegetation_streaming.flight", layer);
	flight.Hills();
	flight.Settle();
	const size_t still = StatsOf(flight.World, flight.Layer).Chunks;
	for (int tick = 1; tick <= 60; ++tick) {
		flight.World.Set(flight.Eye, Transform{CFrame(Vector3{static_cast<float>(tick) * 1.5f, 2.0f, 0.0f})});
		flight.Tick();
	}
	CHECK(StatsOf(flight.World, flight.Layer).Chunks > still + 20);
}

// Under a body a tick waits for them, so those that nobody can reach yet have longer.
TEST_CASE("trunks stand by the time a body can be there", "[vegetation][streaming]") {
	VegetationLayer layer = Garden::Small();
	layer.Species = "Spruce";
	layer.Temperature = 8.0f;
	layer.ViewDistance = 72.0f;
	Garden garden("vegetation_streaming.lead", layer);
	garden.Hills();
	std::map<uint64_t, int> stood;
	for (int tick = 0; tick < 60; ++tick) {
		garden.Tick();
		for (const auto &[key, trunk] : garden.Rows("VegetationTrunk"))
			stood.emplace(key, tick);
	}
	int first = 1000, last = 0;
	for (const auto &[key, trunk] : garden.Rows("VegetationTrunk")) {
		const Vector3 at = garden.World.Get<Transform>(trunk)->Frame.Position;
		const int tick = stood.at(key);
		// Its chunk is no further away than it is itself.
		const float lead = PUBLISH_TICKS + std::hypot(at.X, at.Z) / 2.0f + 0.5f;
		CHECK(static_cast<float>(tick) <= std::max(lead, FIRST_TICKS + 0.5f));
		CHECK(tick >= static_cast<int>(FIRST_TICKS));
		first = std::min(first, tick);
		last = std::max(last, tick);
	}
	REQUIRE(stood.size() > 20);
	// A world that starts is given time, and what is further off no less than before.
	CHECK(first <= static_cast<int>(FIRST_TICKS) + 1);
	CHECK(last <= static_cast<int>(PUBLISH_TICKS + TRUNK_DISTANCE / 2.0f) + 1);

	// One who is put beside trees that had time left has them as soon as any.
	Garden leaps("vegetation_streaming.lead-leaps", layer);
	leaps.Hills();
	for (uint64_t tick = 0; tick <= FIRST_TICKS; ++tick)
		leaps.Tick();
	// New ground, on which work was begun a tick ago.
	leaps.World.Set(leaps.Eye, Transform{CFrame(Vector3{400.0f, 2.0f, 0.0f})});
	leaps.Tick();
	const Vector3 there{440.0f, 2.0f, 0.0f};
	leaps.World.Set(leaps.Eye, Transform{CFrame(there)});
	for (uint64_t tick = 0; tick <= PUBLISH_TICKS; ++tick)
		leaps.Tick();
	const auto now = leaps.Rows("VegetationTrunk");
	garden.World.Set(garden.Eye, Transform{CFrame(there)});
	garden.Settle();
	for (uint64_t tick = 0; tick <= FIRST_TICKS; ++tick)
		garden.Tick();
	size_t near = 0;
	for (const auto &[key, trunk] : garden.Rows("VegetationTrunk")) {
		const Vector3 at = garden.World.Get<Transform>(trunk)->Frame.Position;
		// All of the chunk under the viewer.
		if (at.X < 432.0f || at.X >= 448.0f || at.Z < 0.0f || at.Z >= 16.0f) continue;
		CHECK(now.contains(key));
		++near;
	}
	CHECK(near > 0);
}

TEST_CASE("layers of one world hold the plants they share once", "[vegetation][streaming][share]") {
	Garden garden("vegetation_streaming.levels");
	Store &store = garden.World;
	garden.Hills();
	garden.Settle();
	const auto meshes = [&] {
		std::multiset<uint64_t> out;
		// Not the triangle a pooled mesh holds.
		store.Each<const EditableMesh>([&](Entity, const EditableMesh &mesh) {
			if (mesh.Indices.size() > 3) out.insert(mesh.Signature);
		});
		return out;
	};
	const auto alone = meshes();
	const auto picture = garden.Picture();
	REQUIRE(alone.size() > 8);

	VegetationLayer other = Garden::Small();
	other.DetailScale = 2.0f;
	const Entity second = store.CreateInstance(VegetationLayerClass(), "Second");
	store.Set(second, other);
	store.SetParent(second, garden.Workspace());
	const auto settle = [&] {
		for (int tick = 0; tick < 4000; ++tick) {
			garden.Tick();
			if (tick > 12 && StatsOf(store, second).Waiting == 0) return;
			std::this_thread::sleep_for(std::chrono::microseconds(200));
		}
		FAIL("the second layer never finished growing");
	};
	settle();
	CHECK(StatsOf(store, second).Individuals == StatsOf(store, garden.Layer).Individuals);
	CHECK(meshes() == alone);
	// Each keeps distances of its own.
	std::map<uint32_t, std::set<float>> starts;
	for (const Garden::Drawn &plant : garden.Plants(true))
		starts[plant.Kind.Meshes[0].Id()].insert(plant.Kind.LodDistances[0]);
	REQUIRE_FALSE(starts.empty());
	for (const auto &[mesh, distances] : starts)
		CHECK(distances.size() == 2);

	// The one that made them goes, and the other keeps them.
	store.DestroyInstance(garden.Layer);
	garden.Tick();
	CHECK(meshes() == alone);
	CHECK(garden.Picture() == picture);
	store.DestroyInstance(second);
	garden.Tick();
	CHECK(meshes().empty());
}

TEST_CASE(
	"a walk changes the wood far away in few ticks, and an edit there in the next",
	"[vegetation][streaming][far]"
) {
	VegetationLayer layer = Garden::Small();
	layer.Species = "Spruce, Hazel, Meadow Grass";
	layer.Temperature = 8.0f;
	layer.ViewDistance = 130.0f;
	layer.Density = 0.5f;
	Garden garden("vegetation_streaming.walk", layer);
	Store &store = garden.World;
	garden.Hills();
	garden.Settle();

	// What casts a shadow: a change of it has the wide maps of the sun drawn again.
	const auto casting = [&] {
		std::set<uint64_t> out;
		store.Each<const FoliageField, const VegetationRow>(
			[&](Entity entity, const FoliageField &field, const VegetationRow &) {
				for (const FoliageBatch &batch : field.Batches)
					if (const auto *kind = FindFoliageSpecies(store, entity, batch.Species);
						kind != nullptr && kind->CastShadow)
						out.insert(batch.Key);
			}
		);
		return out;
	};
	// Five seconds at a run.
	std::set<uint64_t> stood = casting();
	REQUIRE(stood.size() > 40);
	const std::set<uint64_t> first = stood;
	constexpr int TICKS = 300;
	int changes = 0;
	size_t bare = 0;
	for (int tick = 1; tick <= TICKS; ++tick) {
		const Vector3 eye{0.16f * float(tick), 2.0f, 0.0f};
		store.Set(garden.Eye, Transform{CFrame(eye)});
		garden.Tick();
		std::this_thread::sleep_for(std::chrono::microseconds(200));
		std::set<uint64_t> now = casting();
		if (now != stood) ++changes;
		stood = std::move(now);
		bare += stood.empty() ? 1 : 0;
	}
	INFO("the wood changed in " << changes << " of " << TICKS << " ticks");
	CHECK(changes >= 2);
	CHECK(changes <= 4);
	CHECK(bare == 0);
	CHECK(stood != first);

	// In the end the same wood stands as grows there at once.
	garden.Settle();
	Garden fresh("vegetation_streaming.walked", layer);
	fresh.Hills();
	fresh.World.Set(fresh.Eye, Transform{CFrame(Vector3{48.0f, 2.0f, 0.0f})});
	fresh.Settle();
	size_t missing = 0;
	std::set<std::array<float, 3>> plants;
	for (const Garden::Drawn &plant : garden.Plants(true))
		plants.insert({plant.At.X, plant.At.Y, plant.At.Z});
	for (const Garden::Drawn &plant : fresh.Plants(true))
		missing += plants.contains({plant.At.X, plant.At.Y, plant.At.Z}) ? 0 : 1;
	CHECK(missing == 0);

	// Whoever clears wood sees it go, however far away it is.
	const Vector3 bareAt{160.0f, 0.0f, 0.0f};
	const auto standing = [&] {
		return std::ranges::count_if(garden.Plants(true), [&](const Garden::Drawn &plant) {
			return std::hypot(plant.At.X - bareAt.X, plant.At.Z - bareAt.Z) < 12.0f;
		});
	};
	REQUIRE(standing() > 0);
	REQUIRE(ClearVegetation(store, garden.Layer, bareAt, 30.0f));
	for (int tick = 0; tick < 3; ++tick)
		garden.Tick();
	CHECK(standing() == 0);
}

// Play in Studio has the wood of a server and of its clients in one process.
TEST_CASE("worlds that stand the same wood divide its far tiles", "[vegetation][streaming][far][share]") {
	VegetationLayer layer = Garden::Small();
	layer.Species = "Spruce, Meadow Grass";
	layer.Temperature = 8.0f;
	layer.ViewDistance = 32.0f;
	layer.FarDistance = 400.0f;
	const auto statsOf = [](Garden &garden) { return StatsOf(garden.World, garden.Layer); };
	std::multiset<Whole> alone;
	size_t tiles = 0;
	{
		Garden only("vegetation_streaming.divide-alone", layer);
		only.Hills();
		only.Settle();
		alone = SprucesOf(only);
		tiles = statsOf(only).Tiles;
		REQUIRE(tiles > 16);
		REQUIRE(alone.size() > 200);
		// Whatever another placed before is gone with its world.
		CHECK(statsOf(only).TilesPlaced == tiles);
	}
	auto first = std::make_unique<Garden>("vegetation_streaming.divide-first", layer);
	Garden second("vegetation_streaming.divide-second", layer);
	first->Hills();
	second.Hills();
	bool settled = false;
	for (int tick = 0; tick < 4000 && !settled; ++tick) {
		first->Tick();
		second.Tick();
		settled = tick > 12 && statsOf(*first).Waiting == 0 && statsOf(second).Waiting == 0;
		std::this_thread::sleep_for(std::chrono::microseconds(200));
	}
	REQUIRE(settled);
	CHECK(SprucesOf(*first) == alone);
	CHECK(SprucesOf(second) == alone);
	CHECK(statsOf(*first).TilesPlaced + statsOf(second).TilesPlaced == tiles);
	CHECK(statsOf(*first).TilesPlaced > 0);
	CHECK(statsOf(second).TilesPlaced > 0);

	// One that comes later places none, and a world that goes takes no tree along.
	const size_t before = statsOf(second).TilesPlaced;
	first.reset();
	second.Settle();
	CHECK(SprucesOf(second) == alone);
	CHECK(statsOf(second).TilesPlaced == before);
	Garden third("vegetation_streaming.divide-third", layer);
	third.Hills();
	third.Settle();
	CHECK(SprucesOf(third) == alone);
	CHECK(statsOf(third).TilesPlaced == 0);

	// Rules of its own are trees of its own.
	third.Change([](VegetationLayer &changed) { changed.Seed += 1; });
	third.Settle();
	CHECK(SprucesOf(third) != alone);
	CHECK(statsOf(third).TilesPlaced == tiles);

	// A world that goes while it is placing leaves its tiles to the one that stays.
	Garden stays("vegetation_streaming.divide-stays", layer);
	stays.Hills();
	stays.Change([](VegetationLayer &changed) { changed.Seed += 2; });
	{
		Garden goes("vegetation_streaming.divide-goes", layer);
		goes.Hills();
		goes.Change([](VegetationLayer &changed) { changed.Seed += 2; });
		for (int tick = 0; tick < 3; ++tick) {
			goes.Tick();
			stays.Tick();
		}
	}
	stays.Settle();
	CHECK(statsOf(stays).Tiles == tiles);
	CHECK(SprucesOf(stays).size() > 200);
}

TEST_CASE("far trees go down with smooth ground that is dug", "[vegetation][streaming][far]") {
	RegisterSceneClasses();
	VegetationLayer layer = Garden::Small();
	layer.Species = "Birch";
	layer.FarDistance = 160.0f;
	Garden garden("vegetation_streaming.far-dug", layer);
	Store &store = garden.World;
	Terrain &recipe = TerrainOf(store);
	recipe.Generator = Name("Flat");
	recipe.Enabled = true;
	SmoothTerrain settings = SmoothTerrainSettings(store);
	settings.Smooth = true;
	store.Set(TerrainInstanceOf(store), settings);
	garden.Settle();
	const auto trees = garden.Plants(true);
	const auto far =
		std::ranges::find_if(trees, [](const Garden::Drawn &tree) { return tree.At.X > 100.0f; });
	REQUIRE(far != trees.end());

	TerrainEdit hole;
	hole.Kind = TerrainEditKind::Subtract;
	hole.Centre = {far->At.X, 0.0, far->At.Z};
	REQUIRE(EditTerrain(store, hole));
	garden.Settle();
	for (int tick = 0; tick < 4; ++tick)
		garden.Tick();
	size_t sunk = 0;
	for (const Garden::Drawn &tree : garden.Plants(true)) {
		TerrainFooting footing;
		REQUIRE(TerrainFootingAt(TerrainSnapshotOf(store), tree.At.X, tree.At.Z, footing));
		CHECK(std::abs(tree.At.Y - footing.Height) < 1.0);
		sunk += footing.Height < -1.0 ? 1 : 0;
	}
	CHECK(sunk > 0);
}

TEST_CASE(
	"what grows past the other mouth of a wormhole stands before anybody comes out of it",
	"[vegetation][streaming][wormhole]"
) {
	const Vector3 here{0.0f, 2.0f, 0.0f}, there{900.0f, 2.0f, 40.0f};
	for (const float far : {0.0f, 160.0f}) {
		INFO("trees to " << far);
		VegetationLayer layer = Garden::Small();
		layer.ViewDistance = 40.0f;
		layer.FarDistance = far;
		Garden garden("vegetation_streaming.mouths", layer);
		Store &store = garden.World;
		RegisterWormholeComponents();
		garden.Hills();
		const auto mouth = [&](const Vector3 &at) {
			const Entity entity = store.Create();
			store.Set(entity, Transform{CFrame(at)});
			store.Set(entity, Wormhole{.Destination = {}, .Size = {2.0f, 2.0f, 2.0f}});
			return entity;
		};
		const Entity near = mouth(here), other = mouth(there);
		const auto look = [&](const Vector3 &from) {
			store.Set(garden.Eye, Transform{CFrame(from)});
			garden.Settle();
		};
		// What is drawn within some metres over the ground of a place.
		const auto round = [&](const Vector3 &place, float reach) {
			std::set<std::array<int, 3>> out;
			for (const bool woody : {false, true})
				for (const Garden::Drawn &plant : garden.Plants(woody))
					if (std::hypot(plant.At.X - place.X, plant.At.Z - place.Z) <= reach)
						out.insert(Garden::Place(plant.At));
			return out;
		};
		look(here + Vector3{1.0f, 0.0f, 0.0f});
		CHECK(round(there, 200.0f).empty());
		const auto trunks = garden.Rows("Part").size();

		Wormhole open = *store.Get<Wormhole>(near);
		open.Destination = other;
		store.Set(near, open);
		garden.Settle();
		const auto before = round(there, 40.0f);
		CHECK(before.size() > 100);
		// Trunks are for who may run into them.
		CHECK(garden.Rows("Part").size() == trunks);

		look(there);
		// Counted, for a list of thousands says nothing.
		const auto after = round(there, 40.0f);
		std::vector<std::array<int, 3>> came, went;
		std::ranges::set_difference(after, before, std::back_inserter(came));
		std::ranges::set_difference(before, after, std::back_inserter(went));
		CHECK(came.size() == 0);
		CHECK(went.size() == 0);
		// And back again, what was left behind is there as well.
		CHECK(round(here, 40.0f).size() > 100);

		// The way up to the mouth counts, so from far off nothing is grown past it.
		look(here + Vector3{0.0f, 0.0f, -300.0f});
		CHECK(round(there, 200.0f).empty());
		look(here + Vector3{0.0f, 0.0f, -30.0f});
		const auto some = round(there, 200.0f);
		CHECK_FALSE(some.empty());
		CHECK(std::ranges::includes(before, some) == (far == 0.0f));

		// Shut, it shows nothing.
		open.Enabled = false;
		store.Set(near, open);
		garden.Settle();
		CHECK(round(there, 200.0f).empty());
	}
}
