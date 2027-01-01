// Plants on round bodies: as many on each square metre everywhere, along the up of their place,
// the same on a server and its clients, and none in water or where somebody dug.

#include "../src/CrownLook.hpp"
#include "../src/FarWoodsTable.hpp"
#include "../src/KeptPatches.hpp"
#include "../src/LowPlants.hpp"
#include "../src/PlanetWoods.hpp"
#include "../src/PlantGeometry.hpp"
#include "../src/RoundPlacement.hpp"

#include <engine/core/math/Noise.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/foliage/FoliageField.hpp>
#include <engine/scene/planets/FarWoods.hpp>
#include <engine/scene/planets/PlanetBake.hpp>
#include <engine/scene/planets/PlanetBiomes.hpp>
#include <engine/scene/planets/PlanetFaces.hpp>
#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/PlanetRivers.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/vegetation/Biomes.hpp>
#include <engine/vegetation/Colour.hpp>
#include <engine/vegetation/Layer.hpp>
#include <engine/vegetation/Streaming.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.vegetation.roundworld")
TEST_DEPENDS("engine.vegetation.streaming")
TEST_DEPENDS("engine.scene.planetbiomes")

using namespace engine;
using namespace engine::vegetation;
using core::Vector3;
using scene::PlanetPlace;

namespace {
	constexpr double RADIUS = 200'000.0;
	constexpr VegetationBudget AMPLE{.Chunks = 64, .Individuals = 64, .Plants = 1 << 20};

	double Length(const PlanetPlace &a) {
		return std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
	}
	PlanetPlace Unit(PlanetPlace a) {
		const double by = 1.0 / Length(a);
		for (double &axis : a)
			axis *= by;
		return a;
	}
	double Dot(const PlanetPlace &a, const PlanetPlace &b) {
		return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
	}

	// Without any, whoever waits for a task does it.
	struct Workers {
		explicit Workers(unsigned count) {
			engine::parallel::Jobs::Stop();
			engine::parallel::Jobs::Start(count);
		}
		~Workers() {
			engine::parallel::Jobs::Stop();
		}
	};

	// A ball in empty space with one layer on it, and somebody who looks at it.
	struct Ball {
		ecs::Store World;
		ecs::Entity Eye, Layer;
		VegetationBudget Budget = AMPLE;

		explicit Ball(const VegetationLayer &layer, const scene::TerrainPlanet &planet = Bare())
			: World("ball") {
			RegisterVegetationClasses();
			scene::InstallServices(World);
			const ecs::Entity terrain = scene::TerrainInstanceOf(World);
			World.GetMutable<scene::SmoothTerrain>(terrain)->Smooth = true;
			World.GetMutable<scene::Terrain>(terrain)->Enabled = false;
			const ecs::Entity body =
				World.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")), "Planet");
			*World.GetMutable<scene::TerrainPlanet>(body) = planet;
			World.SetParent(body, terrain);
			Eye = World.Create();
			World.Set(Eye, scene::Transform{});
			World.SetResource(scene::ActiveCamera{Eye});
			Layer = World.CreateInstance(VegetationLayerClass(), "Layer");
			World.Set(Layer, layer);
			World.SetParent(Layer, scene::ServiceOf(World, ecs::Classes::Find(core::Name("Workspace"))));
		}

		// Warm and damp land all over, so that every place has trees.
		static scene::TerrainPlanet Bare() {
			scene::TerrainPlanet planet;
			planet.Radius = static_cast<float>(RADIUS);
			planet.Position = {};
			planet.Relief = 400.0f;
			planet.HasSea = false;
			planet.Temperature = 22.0f;
			return planet;
		}
		// Everything a planet grows, a few steps around.
		static VegetationLayer Near() {
			VegetationLayer layer;
			layer.Biome = core::Name("Planet");
			layer.ViewDistance = 40.0f;
			layer.GroundDistance = 14.0f;
			layer.FarDistance = 0.0f;
			return layer;
		}
		// A layer of species that grow in any climate, stored in this world.
		void GrowAnywhere(std::initializer_list<const char *> names) {
			VegetationLayer layer = *World.Get<VegetationLayer>(Layer);
			for (const char *name : names) {
				REQUIRE(StoreSpecies(World, Undemanding(name)) != ecs::NULL_ENTITY);
				layer.Species += std::string(layer.Species.empty() ? "" : ", ") + name;
			}
			layer.Biome = {};
			World.Set(Layer, layer);
		}
		static SpeciesRecipe Undemanding(const char *name) {
			SpeciesRecipe recipe = *FindBuiltInSpecies(name);
			recipe.Temperature = {-100.0f, -99.0f, 99.0f, 100.0f};
			recipe.Moisture = recipe.Fertility = {-0.1f, 0.0f, 1.0f, 1.1f};
			ClampSpecies(recipe);
			return recipe;
		}

		scene::TerrainSnapshot Ground() {
			return scene::TerrainSnapshotOf(World);
		}
		// Puts the eye `over` metres above the ground on a side of the body, with the origin there.
		void LookAt(const PlanetPlace &way, double over = 2.0) {
			const scene::TerrainSnapshot ground = Ground();
			const scene::RoundGround::Body &body = ground.Round->Bodies()[0];
			const double out = body.Radius + body.Land->HeightAt(way) + over;
			const world::WorldOrigin origin = world::WorldOriginOf(World);
			std::array<int64_t, 3> steps{};
			for (size_t axis = 0; axis < 3; ++axis)
				steps[axis] = std::llround(way[axis] * out / origin.Step) - origin.Steps[axis];
			REQUIRE(world::ShiftWorldOrigin(World, steps));
			World.Set(
				Eye,
				scene::Transform{
					core::CFrame(world::LocalPositionOf(World, {way[0] * out, way[1] * out, way[2] * out}))
				}
			);
		}
		void Tick(VegetationRole role) {
			World.AdvanceTick(1.0f / 60.0f);
			StreamVegetation(World, role, Budget);
		}
		// Ticks until a worker has told how the woods go on past the last tree.
		std::shared_ptr<const scene::FarWoods> AwaitWoods() {
			for (int tick = 0; tick < 20'000; ++tick) {
				Tick(VegetationRole::Presented);
				if (const auto *const shown = World.Resource<scene::FarWoodsShown>();
					shown != nullptr && shown->Woods != nullptr)
					return shown->Woods;
				std::this_thread::sleep_for(std::chrono::microseconds(500));
			}
			FAIL("no worker told the woods far off");
			return nullptr;
		}
		void Settle(VegetationRole role = VegetationRole::Presented) {
			for (int tick = 0; tick < 20000; ++tick) {
				Tick(role);
				if (tick > 90 && StatsOf(World, Layer).Waiting == 0) return;
				std::this_thread::sleep_for(std::chrono::microseconds(200));
			}
			FAIL("the layer never finished growing");
		}

		// Where the trunks stand in the world, by the plant.
		struct Trunk {
			PlanetPlace At{};
			Vector3 Up;
		};
		std::map<uint64_t, Trunk> Trunks() {
			std::map<uint64_t, Trunk> out;
			const ecs::ClassId trunk = ecs::Classes::Find(core::Name("VegetationTrunk"));
			World.Each<const VegetationRow, const scene::Transform>(
				[&](ecs::Entity entity, const VegetationRow &row, const scene::Transform &place) {
					if (!World.IsA(entity, trunk) || row.Key == 0) return;
					const world::WorldPoint at = world::WorldPointOf(World, place.Frame.Position);
					const Trunk piece{{at.X, at.Y, at.Z}, place.Frame.UpVector()};
					// One that bends is solid in several pieces. The lowest speaks for it.
					const auto [held, first] = out.try_emplace(row.Key, piece);
					if (!first && Length(piece.At) < Length(held->second.At)) held->second = piece;
				}
			);
			return out;
		}
	};

	// The plants of whole squares about the middle of a chunk, with its true area.
	struct Stand {
		std::array<size_t, STRATUM_COUNT> Count{};
		double Area = 0.0;
	};
	Stand GrowAt(
		const GeneratedGround &ground,
		const RoundCells &cells,
		const PlanetSpecies &species,
		const PlacementSettings &settings,
		ChunkKey first,
		int shift,
		int side,
		bool cover
	) {
		Stand stand;
		const auto demands = DemandOf(species.Recipes, settings.Density, cover);
		for (int64_t z = 0; z < side; ++z)
			for (int64_t x = 0; x < side; ++x) {
				const ChunkKey key{first.X + x, first.Z + z, first.Face};
				RoundSoil soil(ground, cells, settings.Zero, !cover);
				std::vector<PlantInstance> plants;
				float altitude = 0.0f;
				PlaceRoundPlants(
					species.Recipes,
					species.Biomes,
					settings,
					soil,
					demands,
					key,
					shift,
					plants,
					altitude,
					cover
				);
				for (const PlantInstance &plant : plants)
					++stand.Count[static_cast<size_t>(plant.Layer)];
				// Two triangles on its corners.
				std::array<PlanetPlace, 4> at{};
				for (size_t corner = 0; corner < 4; ++corner) {
					at[corner] = cells.WayIn(key, shift, double(corner & 1), double(corner >> 1));
					for (double &axis : at[corner])
						axis *= RADIUS;
					// No corner is further from the middle than `HalfDiagonal` says.
					REQUIRE(
						SquaredBetween(at[corner], cells.MiddleOf(key, shift)) <=
						std::pow(cells.HalfDiagonal(key, shift), 2.0)
					);
				}
				const auto triangle = [](const PlanetPlace &a, const PlanetPlace &b, const PlanetPlace &c) {
					const PlanetPlace u{b[0] - a[0], b[1] - a[1], b[2] - a[2]},
						v{c[0] - a[0], c[1] - a[1], c[2] - a[2]};
					return 0.5 * std::sqrt(Dot(u, u) * Dot(v, v) - Dot(u, v) * Dot(u, v));
				};
				stand.Area += triangle(at[0], at[1], at[2]) + triangle(at[3], at[1], at[2]);
			}
		return stand;
	}
}

TEST_CASE("a planet has as many plants on a square metre at a corner of a face as in its middle") {
	Ball ball(Ball::Near());
	const GeneratedGround ground{{}, ball.Ground()};
	const RoundCells cells(ground.Smooth->Round);
	PlanetSpecies species;
	for (const char *name : {"Oak", "Hazel", "Meadow Grass"}) {
		SpeciesRecipe recipe = *FindBuiltInSpecies(name);
		recipe.Slope = recipe.Temperature = recipe.Moisture = recipe.Fertility = recipe.Light =
			recipe.WaterDistance = {-1e6f, -1e6f, 1e6f, 1e6f};
		recipe.PatchStrength = 0.0f;
		recipe.Abundance = 5.0f;
		species.Recipes.push_back(recipe);
		species.Biomes.push_back(0);
	}
	const PlacementSettings settings;
	const int64_t side = cells.Side({});
	REQUIRE(side % (1 << ROUND_WIDEST_SHIFT) == 0);
	for (const bool cover : {false, true}) {
		const int shift = cover ? 0 : 3, wide = cover ? 5 : 9;
		std::array<Stand, 2> stands;
		for (size_t place = 0; place < 2; ++place) {
			const int64_t first = place == 0 ? (side >> shift) / 2 : (side >> shift) - wide;
			stands[place] = GrowAt(ground, cells, species, settings, {first, first, 4}, shift, wide, cover);
		}
		// Squares at a corner are a good deal smaller, or this proves nothing.
		REQUIRE(stands[1].Area < stands[0].Area * 0.8);
		for (size_t stratum = 0; stratum < STRATUM_COUNT; ++stratum) {
			if ((stratum == static_cast<size_t>(Stratum::Ground)) != cover) continue;
			const double middle = double(stands[0].Count[stratum]) / stands[0].Area,
						 corner = double(stands[1].Count[stratum]) / stands[1].Area;
			INFO("stratum " << stratum << ": " << middle << " in the middle, " << corner << " at a corner");
			REQUIRE(stands[0].Count[stratum] > 1500);
			CHECK(std::abs(corner / middle - 1.0) < 0.03);
		}
	}

	// Squares near a place are found once each, on every face that has some, whichever way they are
	// looked for.
	for (const PlanetPlace &way : {
			 Unit({1.0, 1.0, 1.0}), Unit({1.0, 0.9999, 0.2}), PlanetPlace{0.0, 1.0, 0.0}, Unit({0.3, -1, 0.1})
		 }) {
		PlanetPlace foot = way;
		for (double &axis : foot)
			axis *= RADIUS;
		std::vector<ChunkKey> found;
		cells.Within(0, foot, 60.0, 0, found);
		const std::set<ChunkKey> once(found.begin(), found.end());
		CHECK(once.size() == found.size());
		// Every place within reach lies in one of them.
		for (double x = -60.0; x <= 60.0; x += 5.0)
			for (double y = -60.0; y <= 60.0; y += 5.0)
				for (double z = -60.0; z <= 60.0; z += 5.0) {
					PlanetPlace near = Unit({foot[0] + x, foot[1] + y, foot[2] + z});
					const scene::PlanetFacePlace place = scene::PlanetFaceAt(near);
					for (double &axis : near)
						axis *= RADIUS;
					if (SquaredBetween(near, foot) > 60.0 * 60.0) continue;
					REQUIRE(once.contains(
						{std::min(int64_t(place.Across * double(side)), side - 1),
						 std::min(int64_t(place.Down * double(side)), side - 1),
						 int32_t(place.Face)}
					));
				}
	}
}

TEST_CASE("trees of a planet stand along the up of their place, the same ones on every machine") {
	// A pole, the equator where up is +X and -X, a corner where three faces meet, and a place that
	// is none of these.
	const std::array<PlanetPlace, 5> places{
		PlanetPlace{0.0, 1.0, 0.0},
		PlanetPlace{1.0, 0.0, 0.0},
		PlanetPlace{-1.0, 0.0, 0.0},
		Unit({1.0, 1.0, 1.0}),
		Unit({0.4, -0.7, 0.2})
	};
	Ball client(Ball::Near()), server(Ball::Near());
	for (Ball *ball : {&client, &server})
		ball->GrowAnywhere({"Birch", "Hazel", "Meadow Grass"});
	for (const PlanetPlace &way : places) {
		INFO("at " << way[0] << ", " << way[1] << ", " << way[2]);
		client.LookAt(way);
		client.Settle();
		server.LookAt(way);
		server.Settle(VegetationRole::Colliders);
		const std::map<uint64_t, Ball::Trunk> trunks = client.Trunks(), others = server.Trunks();
		REQUIRE(trunks.size() > 10);
		const scene::TerrainSnapshot ground = client.Ground();
		for (const auto &[key, trunk] : trunks) {
			// The wood leans a little by itself.
			REQUIRE(Dot(Unit(trunk.At), {trunk.Up.X, trunk.Up.Y, trunk.Up.Z}) > 0.93);
		}
		const Vector3 eye = client.World.Get<scene::Transform>(client.Eye)->Frame.Position;
		const std::vector<PlantNear> trees =
			StandingPlantsNear(client.World, eye, 40.0f, client.Layer, false);
		REQUIRE(trees.size() > 10);
		for (const PlantNear &tree : trees) {
			const world::WorldPoint at = world::WorldPointOf(client.World, tree.Plant.Position);
			const PlanetPlace up = Unit({at.X, at.Y, at.Z});
			// A degree.
			REQUIRE(Dot(up, {tree.Plant.Up.X, tree.Plant.Up.Y, tree.Plant.Up.Z}) > 0.99984);
			// On the very ground, or a little sunk into it.
			const double over =
				Length({at.X, at.Y, at.Z}) - RADIUS - ground.Round->Bodies()[0].Land->HeightAt(up);
			REQUIRE(over < 0.01);
			REQUIRE(over > -0.6);
		}
		// The server stands every trunk the client has near the eye, to the bit.
		size_t shared = 0;
		for (const auto &[key, trunk] : trunks) {
			const auto held = others.find(key);
			if (held == others.end()) continue;
			++shared;
			REQUIRE(held->second.At == trunk.At);
			REQUIRE(held->second.Up == trunk.Up);
		}
		CHECK(shared == std::min(trunks.size(), others.size()));

		// What is drawn stands the same way, grass too, and nothing is drawn that is no number.
		size_t drawn = 0;
		client.World.Each<const scene::FoliageField, const scene::Transform>(
			[&](ecs::Entity, const scene::FoliageField &field, const scene::Transform &frame) {
				for (const scene::FoliageBatch &batch : field.Batches)
					for (const scene::FoliageInstance &plant : *batch.Instances) {
						const world::WorldPoint at =
							world::WorldPointOf(client.World, frame.Frame.Position + plant.Position);
						const PlanetPlace up = Unit({at.X, at.Y, at.Z});
						const Vector3 stands = scene::FoliageInstanceFrame(plant).UpVector();
						REQUIRE(Dot(up, {stands.X, stands.Y, stands.Z}) > 0.8);
						++drawn;
					}
			}
		);
		CHECK(drawn > trunks.size() * 20);

		// Somebody who asks for plants is told of the same ones.
		const std::vector<PlantNear> asked = PlantsNear(client.World, eye, 20.0f, client.Layer, false);
		CHECK(asked.size() == StandingPlantsNear(client.World, eye, 20.0f, client.Layer, false).size());
		CHECK(asked.size() > 3);

		// The origin moves, and no tree does.
		REQUIRE(world::ShiftWorldOrigin(client.World, {3, -2, 1}));
		client.Settle();
		const std::map<uint64_t, Ball::Trunk> after = client.Trunks();
		REQUIRE(after.size() == trunks.size());
		for (const auto &[key, trunk] : after)
			REQUIRE(std::sqrt(SquaredBetween(trunk.At, trunks.at(key).At)) < 0.002);
	}
}

TEST_CASE("nothing of a planet grows in its sea or where somebody dug, and digging moves no tree beside it") {
	scene::TerrainPlanet planet = Ball::Bare();
	planet.HasSea = true;
	planet.Relief = 2000.0f;
	Ball ball(Ball::Near(), planet);
	ball.GrowAnywhere({"Birch", "Hazel", "Meadow Grass"});
	const scene::TerrainSnapshot bare = ball.Ground();
	const scene::PlanetGround &land = *bare.Round->Bodies()[0].Land;

	// A shore: the first place along a meridian where the land comes out of the water.
	PlanetPlace shore{};
	double before = land.HeightAt({0.0, 0.0, 1.0});
	for (double turn = 0.0; shore == PlanetPlace{} && turn < 1.5; turn += 5.0 / RADIUS) {
		const PlanetPlace way = Unit({0.0, std::sin(turn), std::cos(turn)});
		const double height = land.HeightAt(way);
		if ((before < 0.0) != (height < 0.0)) shore = way;
		before = height;
	}
	REQUIRE(shore != PlanetPlace{});
	ball.LookAt(shore);
	ball.Settle();
	const auto standing = [&] {
		std::map<uint64_t, PlanetPlace> out;
		const Vector3 eye = ball.World.Get<scene::Transform>(ball.Eye)->Frame.Position;
		for (const PlantNear &plant : StandingPlantsNear(ball.World, eye, 30.0f, ball.Layer, false)) {
			const world::WorldPoint at = world::WorldPointOf(ball.World, plant.Plant.Position);
			out.emplace(plant.Plant.Key, PlanetPlace{at.X, at.Y, at.Z});
		}
		return out;
	};
	const std::map<uint64_t, PlanetPlace> trees = standing();
	REQUIRE(trees.size() > 10);
	size_t wet = 0;
	for (const auto &[key, at] : trees)
		wet += land.HeightAt(Unit(at)) < 0.0 ? 1 : 0;
	CHECK(wet == 0);
	// The eye stands half in the water, so most of the ground about it could have been wrong.
	size_t water = 0;
	for (int x = -10; x <= 10; ++x)
		for (int y = -10; y <= 10; ++y)
			water +=
				land.HeightAt(Unit({shore[0] + x * 3.0 / RADIUS, shore[1] + y * 3.0 / RADIUS, shore[2]})) <
						0.0
					? 1
					: 0;
	CHECK(water > 60);

	// A pit, a heap and some paint, each round a tree of its own.
	struct Work {
		scene::TerrainEditKind Kind;
		PlanetPlace At;
	};
	std::vector<Work> works;
	for (const auto &[key, at] : trees) {
		const bool apart =
			std::ranges::all_of(works, [&](const Work &work) { return SquaredBetween(work.At, at) > 100.0; });
		if (!apart || works.size() == 3) continue;
		works.push_back(
			{std::array{
				 scene::TerrainEditKind::Subtract, scene::TerrainEditKind::Add, scene::TerrainEditKind::Paint
			 }[works.size()],
			 at}
		);
	}
	REQUIRE(works.size() == 3);
	constexpr double WIDE = 3.0;
	for (const Work &work : works) {
		scene::TerrainEdit edit;
		edit.Kind = work.Kind;
		edit.Centre = work.At;
		edit.Extent = {static_cast<float>(WIDE), static_cast<float>(WIDE), static_cast<float>(WIDE)};
		edit.Material = 3;
		REQUIRE(scene::EditTerrain(ball.World, edit));
	}
	for (int tick = 0; tick < 30; ++tick)
		ball.Tick(VegetationRole::Presented);
	ball.Settle();
	const std::map<uint64_t, PlanetPlace> left = standing();
	size_t taken = 0;
	for (const auto &[key, at] : trees) {
		double nearest = 1e9;
		for (const Work &work : works)
			nearest = std::min(nearest, std::sqrt(SquaredBetween(work.At, at)));
		const auto now = left.find(key);
		INFO("a tree " << nearest << " m from the middle of an edit");
		if (nearest < WIDE - 1.0) {
			CHECK(now == left.end());
			++taken;
		} else if (nearest > WIDE + 2.0) {
			REQUIRE(now != left.end());
			REQUIRE(std::sqrt(SquaredBetween(now->second, at)) < 0.002);
		}
	}
	CHECK(taken >= 3);
	for (const auto &[key, at] : left)
		REQUIRE(trees.contains(key));
}

TEST_CASE("chunks that tell each other what stands around them grow what each would grow alone") {
	const Workers workers(6);
	VegetationLayer layer = Ball::Near();
	Ball ball(layer);
	const GeneratedGround ground{{}, ball.Ground()};
	const RoundCells cells(ground.Smooth->Round);
	const PlanetSpecies species = PlanetSpeciesOf(ball.World, layer);
	PlacementSettings settings;
	settings.Density = 1.5f;
	const auto demands = DemandOf(species.Recipes, settings.Density, true);

	// The middle of a face, where two of them meet and where three do.
	const int64_t side = cells.Side({});
	std::vector<ChunkKey> keys;
	for (const ChunkKey &first :
		 {ChunkKey{side / 2, side / 2, 1}, ChunkKey{0, side / 3, 4}, ChunkKey{side - 5, side - 5, 2}})
		for (int64_t z = 0; z < 5; ++z)
			for (int64_t x = 0; x < 5; ++x)
				keys.push_back({first.X + x, first.Z + z, first.Face});

	using Plants = std::vector<PlantInstance>;
	RoundStands stands;
	std::vector<std::array<Plants, 2>> shared(keys.size());
	{
		// All of them at once, so that several want the same neighbour at the same time.
		engine::parallel::TaskScope scope("chunks", engine::parallel::TaskLane::Background);
		for (size_t at = 0; at < keys.size(); ++at)
			for (const bool cover : {true, false})
				scope.Start("chunk", [&, at, cover] {
					RoundSoil soil(ground, cells, settings.Zero);
					float altitude = 0.0f;
					PlaceRoundChunk(
						species.Recipes,
						species.Biomes,
						settings,
						soil,
						stands,
						demands,
						keys[at],
						cover,
						shared[at][cover ? 1 : 0],
						altitude
					);
				});
		scope.Join();
	}
	std::array<size_t, STRATUM_COUNT> grown{};
	for (size_t at = 0; at < keys.size(); ++at) {
		CAPTURE(at);
		RoundSoil soil(ground, cells, settings.Zero);
		Plants alone;
		float altitude = 0.0f;
		PlaceRoundPlants(
			species.Recipes, species.Biomes, settings, soil, demands, keys[at], 0, alone, altitude, true
		);
		Plants both = shared[at][0];
		both.insert(both.end(), shared[at][1].begin(), shared[at][1].end());
		REQUIRE(both.size() == alone.size());
		size_t other = 0;
		for (size_t plant = 0; plant < alone.size(); ++plant) {
			const PlantInstance &a = alone[plant], &b = both[plant];
			++grown[static_cast<size_t>(a.Layer)];
			other += a.Key != b.Key || a.Species != b.Species || a.Variant != b.Variant ||
					 a.Position != b.Position || a.Scale != b.Scale || a.Tint.G != b.Tint.G;
		}
		CHECK(other == 0);
	}
	CAPTURE(grown[0], grown[1], grown[2]);
	CHECK(grown[0] > 50);
	CHECK(grown[1] > 200);
	CHECK(grown[2] > 20'000);
}

TEST_CASE("a patch that many jobs ask for is made once, and only the last ones are kept") {
	const Workers workers(6);
	struct Sum {
		int64_t Of = 0;
		size_t Weight() const {
			return 10;
		}
	};
	std::vector<ChunkKey> keys;
	for (int64_t x = 0; x < 40; ++x)
		keys.push_back({x, -x, 1});
	std::atomic<int> made{0};
	std::atomic<bool> wrong{false};
	// Each of the second level is the sum of its neighbours on the first.
	const auto ask = [&](KeptPatches<Sum> &patches) {
		const auto sums = patches.Take(1, keys, [&](ChunkKey key, Sum &out) {
			const std::array<ChunkKey, 2> of{key, ChunkKey{key.X + 1, key.Z - 1, key.Face}};
			for (const auto &low : patches.Take(0, of, [&](ChunkKey at, Sum &one) {
					 std::this_thread::sleep_for(std::chrono::microseconds(100));
					 one.Of = at.X;
					 ++made;
				 }))
				out.Of += low->Of;
		});
		for (size_t at = 0; at < keys.size(); ++at)
			if (sums[at]->Of != 2 * keys[at].X + 1) wrong = true;
	};
	const auto askAtOnce = [&](KeptPatches<Sum> &patches) {
		engine::parallel::TaskScope scope("askers", engine::parallel::TaskLane::Background);
		for (int asker = 0; asker < 12; ++asker)
			scope.Start("ask", [&] { ask(patches); });
		scope.Join();
	};
	KeptPatches<Sum> all(1000);
	askAtOnce(all);
	CHECK(made.load() == 41);
	CHECK(all.Weight() == 810);
	all.Clear();
	CHECK(all.Weight() == 0);
	ask(all);
	CHECK(made.load() == 82);

	KeptPatches<Sum> few(100);
	askAtOnce(few);
	CHECK(made.load() > 82 + 41);
	CHECK(few.Weight() <= 100);
	CHECK_FALSE(wrong.load());
}

TEST_CASE("no tree of a planet stands in a river, and the woods go on to its banks") {
	scene::TerrainPlanet planet = Ball::Bare();
	planet.Seed = 7;
	planet.Relief = 5'000.0f;
	planet.HasSea = true;
	scene::PlanetBakeOptions options;
	options.Side = 128, options.Samples = 4'000;
	const auto land = scene::PlanetGround::Make(planet, scene::BakePlanet(planet, options));
	const scene::PlanetRivers *const rivers = land->AllRivers();
	REQUIRE(rivers != nullptr);
	scene::PlanetSet set;
	set.Bodies[0].Planet = planet, set.Count = 1;
	Ball ball(Ball::Near(), planet);
	GeneratedGround ground{{}, ball.Ground()};
	ground.Smooth->Round = scene::RoundGround::Make(set, std::span(&land, 1));
	const RoundCells cells(ground.Smooth->Round);
	const PlanetSpecies species = PlanetSpeciesOf(ball.World, Ball::Near());
	const PlacementSettings settings;
	const auto demands = DemandOf(species.Recipes, settings.Density, false);

	constexpr int SHIFT = 2;
	size_t places = 0, deep = 0, wrong = 0, beside = 0;
	for (const scene::PlanetRivers::Node &node : rivers->Nodes()) {
		if (places >= 24) break;
		if (node.Width < 12.0f || node.Level < 20.0f || land->LakeAt(node.Way).Share > 0.0f) continue;
		const scene::PlanetClimate climate = land->ClimateAt(node.Way, node.Level);
		if (climate.Temperature < 12.0f || climate.Moisture < 0.6f) continue;
		++places;
		const scene::PlanetFacePlace place = scene::PlanetFaceAt(node.Way);
		const double side = double(cells.Side({}) >> SHIFT);
		const ChunkKey key{int64_t(place.Across * side), int64_t(place.Down * side), int32_t(place.Face)};
		RoundSoil soil(ground, cells, settings.Zero, true);
		std::vector<PlantInstance> plants;
		float altitude = 0.0f;
		PlaceRoundPlants(
			species.Recipes, species.Biomes, settings, soil, demands, key, SHIFT, plants, altitude, false
		);
		for (int z = 0; z < 24; ++z)
			for (int x = 0; x < 24; ++x) {
				scene::PlanetRiver river;
				const PlanetPlace way = cells.WayIn(key, SHIFT, (x + 0.5) / 24.0, (z + 0.5) / 24.0);
				deep += land->RiverAt(way, 0.0, river) && river.Away < -0.2 * river.Half ? 1 : 0;
			}
		for (const PlantInstance &plant : plants) {
			if (plant.Layer != Stratum::Canopy) continue;
			const PlanetPlace way = Unit({plant.Position.X, plant.Position.Y, plant.Position.Z});
			scene::PlanetRiver river;
			if (!land->RiverAt(way, 25.0, river)) continue;
			// A tree is put on ground that is even over some metres, and so it may be a little off.
			const bool wet = river.Away < -0.5 && land->HeightAt(way) < river.Surface - 0.1;
			(wet ? wrong : beside) += 1;
		}
	}
	INFO(
		places << " places, " << deep << " points in water, " << wrong << " trees there, " << beside
			   << " beside"
	);
	CHECK(places > 8);
	CHECK(deep > 500);
	CHECK(wrong == 0);
	CHECK(beside > 100);
}

TEST_CASE("far trees of a planet are the ones whose trunks stand near by") {
	VegetationLayer layer = Ball::Near();
	layer.FarDistance = 420.0f;
	Ball ball(layer);
	ball.GrowAnywhere({"Birch"});
	const PlanetPlace way = Unit({1.0, 1.0, 1.0});
	ball.LookAt(way);
	ball.Settle();
	CHECK(StatsOf(ball.World, ball.Layer).Tiles > 20);
	std::vector<Vector3> drawn;
	ball.World.Each<const scene::FoliageField, const scene::Transform>(
		[&](ecs::Entity, const scene::FoliageField &field, const scene::Transform &frame) {
			for (const scene::FoliageBatch &batch : field.Batches)
				for (const scene::FoliageInstance &plant : *batch.Instances)
					drawn.push_back(frame.Frame.Position + plant.Position);
		}
	);
	const Vector3 eye = ball.World.Get<scene::Transform>(ball.Eye)->Frame.Position;
	float furthest = 0.0f;
	for (const Vector3 &at : drawn)
		furthest = std::max(furthest, (at - eye).Magnitude());
	CHECK(furthest > 400.0f);
	const std::vector<PlantNear> trees = StandingPlantsNear(ball.World, eye, 40.0f, ball.Layer, false);
	REQUIRE(trees.size() > 10);
	for (const PlantNear &tree : trees)
		REQUIRE(std::ranges::count_if(drawn, [&](const Vector3 &at) {
					return (at - tree.Plant.Position).Magnitude() < 0.01f;
				}) == 1);

	// High over the ground nothing of it is grown, however far the layer reaches.
	ball.LookAt(way, 5000.0);
	ball.Settle();
	const VegetationStats high = StatsOf(ball.World, ball.Layer);
	CHECK(high.Tiles == 0);
	CHECK(high.Chunks == 0);
	// And so a planet that comes and goes takes its plants along.
	ball.LookAt(way);
	ball.Settle();
	CHECK(StatsOf(ball.World, ball.Layer).Tiles > 20);
	std::vector<ecs::Entity> bodies;
	ball.World.Each<const scene::TerrainPlanet>([&](ecs::Entity entity, const scene::TerrainPlanet &) {
		bodies.push_back(entity);
	});
	for (const ecs::Entity body : bodies)
		ball.World.DestroyInstance(body);
	for (int tick = 0; tick < 200; ++tick)
		ball.Tick(VegetationRole::Presented);
	CHECK(ball.Trunks().empty());
}

TEST_CASE("an eye that flies over a planet finds its trees grown where it comes to") {
	VegetationLayer layer = Ball::Near();
	layer.FarDistance = 420.0f;
	Ball ball(layer);
	ball.GrowAnywhere({"Birch"});
	const auto along = [](double metres) {
		const double turn = metres / RADIUS;
		return Unit({std::sin(turn), 0.3, std::cos(turn)});
	};
	const auto missing = [&] { return StatsOf(ball.World, ball.Layer).NearestMissing; };
	ball.LookAt(along(0.0), 60.0);
	ball.Tick(VegetationRole::Presented);
	CHECK(missing() > 0.0f);
	ball.Settle();
	CHECK(missing() == 0.0f);
	// Four metres a tick, for long enough to be known as its speed.
	constexpr double SPEED = 4.0;
	double gone = 0.0;
	for (int tick = 0; tick < 60; ++tick) {
		ball.LookAt(along(gone += SPEED), 60.0);
		ball.Tick(VegetationRole::Presented);
		for (int wait = 0; wait < 5000 && missing() > 0.0f; ++wait) {
			// Another tick at the same place would be an eye that slows down.
			ball.LookAt(along(gone += SPEED), 60.0);
			ball.Tick(VegetationRole::Presented);
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
	}
	// So the next seventy ticks need no worker to be done with anything.
	for (int step = 0; step < 4; ++step) {
		ball.LookAt(along(gone += SPEED * 17.5), 60.0);
		ball.Tick(VegetationRole::Presented);
		const float nearest = missing();
		CAPTURE(step, nearest);
		CHECK((nearest == 0.0f || nearest > layer.FarDistance));
	}
}

TEST_CASE("a camera that flies low over a planet is waited for by nothing and finds the ground grown") {
	const Workers workers(6);
	VegetationLayer layer = Ball::Near();
	layer.ViewDistance = 80.0f;
	Ball ball(layer);
	ball.GrowAnywhere({"Birch", "Meadow Grass"});
	const auto along = [](double metres) {
		const double turn = metres / RADIUS;
		return Unit({std::sin(turn), 0.3, std::cos(turn)});
	};
	const auto cover = [&](double metres) {
		const Vector3 eye = ball.World.Get<scene::Transform>(ball.Eye)->Frame.Position;
		const PlanetPlace from = along(0.0), to = along(metres);
		Vector3 spot = eye;
		spot.X += static_cast<float>((to[0] - from[0]) * RADIUS);
		spot.Y += static_cast<float>((to[1] - from[1]) * RADIUS);
		spot.Z += static_cast<float>((to[2] - from[2]) * RADIUS);
		return StandingPlantsNear(ball.World, spot, 4.0f, ball.Layer, true).size() -
			   StandingPlantsNear(ball.World, spot, 4.0f, ball.Layer, false).size();
	};
	const auto body = [&] {
		const ecs::Entity model = ball.World.Create(), root = ball.World.Create();
		ball.World.Set(root, *ball.World.Get<scene::Transform>(ball.Eye));
		ball.World.Set(model, scene::Character{.Root = root, .Humanoid = {}});
		ball.World.Set(model, scene::RosterMember{});
		return model;
	};
	const auto hold = [](auto during) {
		std::atomic<bool> release{false};
		std::atomic<unsigned> held{0};
		engine::parallel::TaskScope busy("busy", engine::parallel::TaskLane::Background);
		for (int index = 0; index < 6; ++index)
			busy.Start("hold", [&] {
				held.fetch_add(1);
				while (!release.load())
					std::this_thread::sleep_for(std::chrono::milliseconds(1));
			});
		// As many as may run at once: half the pool.
		while (held.load() < 3)
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		during();
		release.store(true);
		busy.Join();
	};

	ball.LookAt(along(0.0));
	hold([&] {
		// Trunks are due long before these ticks are over, and nobody could run into one.
		for (int tick = 0; tick < 60; ++tick)
			ball.Tick(VegetationRole::Presented);
		CHECK(ball.Trunks().empty());
		// Somebody on foot is waited for however busy the workers are.
		const ecs::Entity walker = body();
		for (int tick = 0; tick < 60; ++tick)
			ball.Tick(VegetationRole::Presented);
		CHECK(ball.Trunks().size() > 5);
		ball.World.Destroy(walker);
	});
	ball.Settle();
	const std::map<uint64_t, Ball::Trunk> trunks = ball.Trunks();
	const size_t grown = StatsOf(ball.World, ball.Layer).GroundPlants;
	REQUIRE(grown > 100);
	REQUIRE(cover(0.0) > 10);
	CHECK(cover(45.0) == 0);

	// The origin moves under a flight each kilometre, and what stands has no work left to do.
	hold([&] {
		REQUIRE(world::ShiftWorldOrigin(ball.World, {2, 1, -1}));
		for (int tick = 0; tick < 3; ++tick)
			ball.Tick(VegetationRole::Presented);
		const VegetationStats after = StatsOf(ball.World, ball.Layer);
		CHECK(after.Waiting == 0);
		CHECK(after.GroundPlants == grown);
		CHECK(ball.Trunks().size() == trunks.size());
		// But what somebody may run into is worked out anew, for the last bit of it.
		const ecs::Entity walker = body();
		ball.Tick(VegetationRole::Presented);
		CHECK(StatsOf(ball.World, ball.Layer).Waiting > 0);
		ball.World.Destroy(walker);
	});
	ball.Settle();
	for (const auto &[key, trunk] : ball.Trunks())
		REQUIRE(std::sqrt(SquaredBetween(trunk.At, trunks.at(key).At)) < 0.002);

	// Fifty metres a second: what lies half a second and more ahead of the grass around the eye.
	double gone = 0.0;
	for (int tick = 0; tick < 90; ++tick) {
		ball.LookAt(along(gone += 50.0 / 60.0));
		ball.Tick(VegetationRole::Presented);
	}
	for (int wait = 0; wait < 20000 && StatsOf(ball.World, ball.Layer).Waiting > 0; ++wait) {
		ball.Tick(VegetationRole::Presented);
		std::this_thread::sleep_for(std::chrono::microseconds(200));
	}
	CHECK(cover(0.0) > 10);
	CHECK(cover(45.0) > 10);
}

TEST_CASE("a layer of a whole planet grows each biome where the planet has it") {
	Ball ball(Ball::Near());
	const PlanetSpecies all = PlanetSpeciesOf(ball.World, Ball::Near());
	REQUIRE(all.Recipes.size() == all.Biomes.size());
	uint32_t grown = 0;
	for (const uint32_t biomes : all.Biomes) {
		CHECK(biomes != 0);
		grown |= biomes;
	}
	// All of them but the ice.
	CHECK(grown == (uint32_t{1} << scene::PLANET_BIOMES) - 2);

	// One biome keeps to its own share, a list by biome takes the place of what grows there, and a
	// plain one belongs to none.
	VegetationLayer layer = Ball::Near();
	layer.Biome = core::Name("Desert");
	const uint32_t desert = uint32_t{1} << scene::FindPlanetBiome("Desert");
	for (const uint32_t biomes : PlanetSpeciesOf(ball.World, layer).Biomes)
		CHECK(biomes == desert);
	layer.Biome = core::Name("Planet");
	layer.Species = " Desert : Oak, Nothing At All ;Savanna:Oak, Fern";
	const PlanetSpecies given = PlanetSpeciesOf(ball.World, layer);
	const uint32_t both = desert | uint32_t{1} << scene::FindPlanetBiome("Savanna");
	size_t deserts = 0;
	for (size_t index = 0; index < given.Recipes.size(); ++index) {
		if (given.Recipes[index].Name == "Oak") CHECK((given.Biomes[index] & both) == both);
		if ((given.Biomes[index] & desert) != 0) ++deserts;
	}
	CHECK(deserts == 1);
	layer.Species = "Oak, Fern";
	layer.Biome = {};
	const PlanetSpecies plain = PlanetSpeciesOf(ball.World, layer);
	CHECK(plain.Recipes.size() == 2);
	CHECK(plain.Biomes == std::vector<uint32_t>{0, 0});
}

namespace {
	// The linear colour in one page of the table of a planet, zero where no tree stands.
	core::Color3 LeavesFromAfar(
		const scene::FarWoods &far,
		const scene::PlanetGround &land,
		const PlanetPlace &here,
		double height,
		size_t page
	) {
		using scene::FarWoods;
		const scene::PlanetClimate climate = land.ClimateAt(here, height);
		const auto texel = [](float at, uint32_t count) {
			return size_t(std::clamp(at, 0.0f, 1.0f) * float(count - 1) + 0.5f);
		};
		const size_t warmth = texel(
						 (climate.Temperature - FarWoods::COLDEST) / (FarWoods::WARMEST - FarWoods::COLDEST),
						 FarWoods::WARMTHS
					 ),
					 damp = texel(climate.Moisture, FarWoods::DAMPS),
					 water = texel(
						 scene::PlanetOverWaterAt(land, here, height) / FarWoods::HIGHEST, FarWoods::WATERS
					 );
		const std::array<uint8_t, 4> &kept = (*far.Pages)
			[FarWoods::PAGE * page + (water * FarWoods::DAMPS + damp) * FarWoods::WARMTHS + warmth];
		const auto lit = [](uint8_t part) { return float(part) * float(part) / 65025.0f; };
		return core::Color3{lit(kept[0]), lit(kept[1]), lit(kept[2])};
	}
	// What their crowns make of their leaves for an eye far off.
	std::vector<core::Color3>
	LooksOf(const std::vector<SpeciesRecipe> &species, const PlacementSettings &settings) {
		std::vector<core::Color3> looks;
		for (const SpeciesRecipe &recipe : species)
			looks.push_back(
				recipe.Layer == Stratum::Canopy ? CrownLook(recipe, settings.Seed, settings.Season)
												: core::Color3{1.0f, 1.0f, 1.0f}
			);
		return looks;
	}
}

// Measured beside that, in woods of one species each on the built-in planet from 350 m up: of the light that
// an even cover of their leaves would send, a hemlock and a redwood sent a third, a spruce 0.7, a mahogany
// 0.55 and a beech all of it. `terrain-woods.glsl` has what all cones and all other trees have in common.
TEST_CASE("a crown is as dark from afar as its own leaves make it") {
	const auto look = [](std::string_view name, uint64_t seed = 1) {
		const SpeciesRecipe *const recipe = FindBuiltInSpecies(name);
		REQUIRE(recipe != nullptr);
		return CrownLook(*recipe, seed, 0.25f);
	};
	const core::Color3 spruce = look("Spruce"), meranti = look("Meranti"), flame = look("Flame Tree");
	CAPTURE(spruce.G, look("Hemlock").G, look("Redwood").G, meranti.G, look("Mahogany").G, flame.R, flame.G);
	CHECK(look("Hemlock").G < 0.6f * spruce.G);
	// What is dense keeps its own light out.
	CHECK(look("Redwood").G < 0.48f * spruce.G);
	CHECK(look("Mahogany").G < 0.42f * spruce.G);
	// Its red leaves do not show: each plant is tinted to the green of its place.
	CHECK(std::abs(flame.R - flame.G) < 0.2f);
	// Of the same individuals, so nobody who makes the table anew sees a wood change.
	CHECK(look("Spruce").G == spruce.G);
	// A tree with thinner leaves is the brighter one, whatever else it is.
	SpeciesRecipe thin = *FindBuiltInSpecies("Hemlock");
	thin.LeafCount *= 0.3f;
	CHECK(CrownLook(thin, 1, 0.25f).G > 1.2f * look("Hemlock").G);

	// A low tree among high ones is hidden by them, so it gives less of its colour to a wood of both. How
	// much, by what a wood of each alone looks like.
	const auto given = [](float height) {
		std::vector<SpeciesRecipe> both{*FindBuiltInSpecies("Redwood"), *FindBuiltInSpecies("Redwood")};
		both[1].Height = height;
		both[1].LeafColour = both[1].LeafAccent = {0.5f, 0.02f, 0.02f};
		const auto red = [](const std::vector<SpeciesRecipe> &species) {
			const std::vector<uint32_t> biomes(
				species.size(), 1u << size_t(scene::PlanetBiome::TemperateRainForest)
			);
			const std::atomic<bool> cancelled{false};
			const auto far =
				MakeFarWoods(species, biomes, PlacementSettings{}, {56.0f, 160.0f, 1600.0f}, cancelled);
			double sum = 0.0;
			for (size_t at = scene::FarWoods::PAGE; at < 2 * scene::FarWoods::PAGE; ++at)
				sum += std::pow(double((*far->Pages)[at][0]) / 255.0, 2.0);
			return sum;
		};
		const double green = red({both[0]});
		return (red(both) - green) / (red({both[1]}) - green);
	};
	const double low = given(14.0f), even = given(FindBuiltInSpecies("Redwood")->Height);
	CAPTURE(low, even);
	CHECK(std::abs(even - 0.5) < 0.05);
	CHECK(low < 0.8 * even);
}

// What draws woods from afar takes them from `PlanetWoods`, so its numbers are held against trees that
// stand: every biome on some of its places, a grid of points on each, under a crown or not.
TEST_CASE("forests of a planet close their roof, open land is open, and both are as PlanetWoods says") {
	scene::TerrainPlanet planet = Ball::Bare();
	// With this seed it has every biome.
	planet.Seed = 4;
	planet.Temperature = 14.0f;
	planet.HasSea = true;
	Ball ball(Ball::Near(), planet);
	const GeneratedGround ground{{}, ball.Ground()};
	const RoundCells cells(ground.Smooth->Round);
	const PlanetSpecies species = PlanetSpeciesOf(ball.World, Ball::Near());
	const scene::PlanetGround &land = *ground.Smooth->Round->Bodies()[0].Land;
	const PlacementSettings settings;
	const auto demands = DemandOf(species.Recipes, settings.Density, false);
	PlanetWoods woods(settings.Seed);

	// Of one biome: how many points there were and under a crown, and what was told and what stood,
	// summed over them.
	struct Seen {
		int Places = 0;
		double Points = 0.0, Under = 0.0, Told = 0.0;
		WoodSample Is, Said;
		// The linear colour of the crowns, and what whoever draws them from afar is told of it. How far one
		// is from the other, squared, by the groves of the place and by the mean of the climate.
		core::Color3 Leaves{0.0f, 0.0f, 0.0f}, Far{0.0f, 0.0f, 0.0f};
		double ByGrove = 0.0, ByMean = 0.0, Looked = 0.0;
	};
	const std::atomic<bool> cancelled{false};
	const std::shared_ptr<const scene::FarWoods> far =
		MakeFarWoods(species.Recipes, species.Biomes, settings, {56.0f, 160.0f, 1600.0f}, cancelled);
	const std::vector<core::Color3> looks = LooksOf(species.Recipes, settings);
	REQUIRE(far->Planets == 1);
	const auto tableAt = [&](const PlanetPlace &here, double height, size_t page) {
		return LeavesFromAfar(*far, land, here, height, page);
	};
	// The last is for places where several biomes meet and none has much.
	std::array<Seen, scene::PLANET_BIOMES + 1> biomes{};
	size_t strangers = 0;
	const auto add = [](WoodSample &sum, const WoodSample &one, double by) {
		const auto weight = static_cast<float>(by);
		sum.CrownWidth += one.CrownWidth * weight;
		sum.Height += one.Height * weight;
	};
	constexpr int SHIFT = 3, POINTS = 14, PLACES = 14;
	// Metres along the land for each one down.
	constexpr double ALONG = 2.7;
	// Where trees stand in groups with much room between, those places have a group or two.
	constexpr double CROWNS = 200.0;
	for (uint64_t draw = 0; draw < 40000; ++draw) {
		const auto axis = [&](uint64_t which) {
			return double(core::math::noise::Mix(draw * 3 + which) >> 11) / 4503599627370496.0 - 1.0;
		};
		const PlanetPlace way = Unit({axis(0), axis(1), axis(2)});
		const double high = land.HeightAt(way);
		if (high < 0.3) continue;
		const scene::PlanetBiomeShares shares = scene::PlanetBiomesAt(land, way, high);
		const size_t most = size_t(std::ranges::max_element(shares) - shares.begin()),
					 biome = shares[most] < 0.35f ? scene::PLANET_BIOMES : most;
		Seen &seen = biomes[biome];
		const bool enough = seen.Under >= CROWNS || BiomeWoods()[most].Stands == WoodStand::None;
		if ((biome == most && shares[most] < 0.5f) || (seen.Places >= PLACES && enough)) continue;
		++seen.Places;
		const scene::PlanetFacePlace place = scene::PlanetFaceAt(way);
		const double side = double(cells.Side({}) >> SHIFT);
		const ChunkKey key{int64_t(place.Across * side), int64_t(place.Down * side), int32_t(place.Face)};
		RoundSoil soil(ground, cells, settings.Zero, true);
		std::vector<PlantInstance> plants;
		float altitude = 0.0f;
		PlaceRoundPlants(
			species.Recipes, species.Biomes, settings, soil, demands, key, SHIFT, plants, altitude, false
		);
		// Trees and shrubs of a biome that has a small part of the place.
		strangers += static_cast<size_t>(std::ranges::count_if(plants, [&](const PlantInstance &plant) {
			const uint32_t homes = species.Biomes[plant.Species];
			if (plant.Layer == Stratum::Ground || homes == 0) return false;
			const PlanetPlace foot = Unit({plant.Position.X, plant.Position.Y, plant.Position.Z});
			const scene::PlanetBiomeShares there = scene::PlanetBiomesAt(land, foot, land.HeightAt(foot));
			float share = 0.0f;
			for (size_t home = 0; home < there.size(); ++home)
				if ((homes >> home & 1u) != 0) share = std::max(share, there[home]);
			return share < 0.09f;
		}));
		std::erase_if(plants, [](const PlantInstance &plant) { return plant.Layer != Stratum::Canopy; });
		std::vector<PlanetPlace> feet;
		for (const PlantInstance &plant : plants) {
			feet.push_back(Unit({plant.Position.X, plant.Position.Y, plant.Position.Z}));
			for (double &at : feet.back())
				at *= RADIUS;
		}
		const auto footAt = [&](double across, double down) {
			PlanetPlace foot = cells.WayIn(key, SHIFT, across, down);
			for (double &at : foot)
				at *= RADIUS;
			return foot;
		};
		// Not at the rim, where crowns of the next square hang in.
		for (int z = 1; z < POINTS - 1; ++z)
			for (int x = 1; x < POINTS - 1; ++x) {
				const PlanetPlace foot = footAt((x + 0.5) / POINTS, (z + 0.5) / POINTS);
				const PlanetPlace here = Unit(foot);
				const double height = land.HeightAt(here);
				const PlanetPlace beside = footAt((x + 1.0) / POINTS, (z + 0.5) / POINTS),
								  below = footAt((x + 0.5) / POINTS, (z + 1.0) / POINTS);
				const double rise = std::hypot(
					(land.HeightAt(Unit(beside)) - height) / std::sqrt(SquaredBetween(beside, foot)),
					(land.HeightAt(Unit(below)) - height) / std::sqrt(SquaredBetween(below, foot))
				);
				const WoodSample said = woods.At(
					scene::PlanetBiomesAt(land, here, height),
					foot,
					static_cast<float>(std::atan(rise) * 180.0 / std::numbers::pi),
					scene::PlanetOverWaterAt(land, here, height)
				);
				++seen.Points;
				seen.Told += said.Cover;
				add(seen.Said, said, said.Cover);
				// The highest crown over the point is the one seen.
				const PlantInstance *top = nullptr;
				float topmost = 0.0f;
				for (size_t index = 0; index < plants.size(); ++index) {
					const PlantInstance &plant = plants[index];
					const SpeciesRecipe &recipe = species.Recipes[plant.Species];
					const double crown = CrownRadius(recipe, plant.Variant, plant.Scale);
					if (SquaredBetween(feet[index], foot) > crown * crown) continue;
					if (top != nullptr && recipe.Height * plant.Scale <= topmost) continue;
					top = &plant;
					topmost = recipe.Height * plant.Scale;
				}
				if (top == nullptr) continue;
				const SpeciesRecipe &recipe = species.Recipes[top->Species];
				++seen.Under;
				add(seen.Is, {1.0f, 2.0f * CrownRadius(recipe, top->Variant, top->Scale), topmost}, 1.0);
			}
		// Who looks at a wood from afar looks along the land, where the high trees hide the low ones. So the
		// colours are held against the first crown on a way down that is 20 degrees steep.
		const PlanetPlace corner = footAt(0.0, 0.0), right = footAt(1.0, 0.0), down = footAt(0.0, 1.0);
		const auto along = [&](const PlanetPlace &foot, const PlanetPlace &end) {
			double dot = 0.0, square = 0.0;
			for (size_t at = 0; at < foot.size(); ++at) {
				dot += (foot[at] - corner[at]) * (end[at] - corner[at]);
				square += (end[at] - corner[at]) * (end[at] - corner[at]);
			}
			return dot / square;
		};
		const double wide = std::sqrt(SquaredBetween(right, corner)),
					 deep = std::sqrt(SquaredBetween(down, corner));
		for (int z = 0; z < POINTS; ++z)
			for (int x = 0; x < POINTS; ++x) {
				size_t met = plants.size();
				double highest = 0.0;
				for (size_t index = 0; index < plants.size(); ++index) {
					const PlantInstance &plant = plants[index];
					const SpeciesRecipe &recipe = species.Recipes[plant.Species];
					const double crown = CrownRadius(recipe, plant.Variant, plant.Scale),
								 tall = recipe.Height * plant.Scale, bare = tall * recipe.BareStem;
					// The square goes on with itself at its ends.
					double aside = (along(feet[index], right) - (x + 0.5) / POINTS);
					aside = (aside - std::round(aside)) * wide;
					if (std::abs(aside) >= crown) continue;
					double ahead = along(feet[index], down) - (z + 0.5) / POINTS;
					ahead *= deep;
					for (ahead -= std::floor((ahead + crown) / deep) * deep; ahead - crown < tall * ALONG;
						 ahead += deep)
						for (int step = 8; step >= -8; --step) {
							const double off = crown * step / 8.0, height = (ahead + off) / ALONG;
							if (height <= highest || height < bare || height > tall) continue;
							const double part = (tall - height) / (tall - bare),
										 reach = crown * (recipe.Crown == CrownShape::Cone ? part : 1.0);
							if (off * off + aside * aside > reach * reach) continue;
							highest = height;
							met = index;
						}
				}
				if (met == plants.size()) continue;
				const PlantInstance &plant = plants[met];
				const PlanetPlace here = Unit(feet[met]);
				const double height = land.HeightAt(here);
				const core::Color3 mean = tableAt(here, height, 1);
				if (mean.G <= 0.0f) continue;
				const core::Color3 is =
					SeenLeaves(species.Recipes[plant.Species]) * plant.Tint * looks[plant.Species];
				core::Color3 grove{0.0f, 0.0f, 0.0f};
				const float at = scene::GroveAt(feet[met], far->Shift);
				for (uint32_t kind = 0; kind < scene::FarWoods::KINDS; ++kind)
					grove = grove + tableAt(here, height, 2 + kind) *
										scene::GroveShare(
											at,
											float(kind) / float(scene::FarWoods::KINDS),
											float(kind + 1) / float(scene::FarWoods::KINDS)
										);
				const auto apart = [&](const core::Color3 &told) {
					const core::Color3 off = is + told * -1.0f;
					return double(off.R * off.R + off.G * off.G + off.B * off.B);
				};
				seen.ByGrove += apart(grove);
				seen.ByMean += apart(mean);
				seen.Far = seen.Far + mean;
				seen.Leaves = seen.Leaves + is;
				++seen.Looked;
			}
	}
	CHECK(strangers == 0);
	double byGrove = 0.0, byMean = 0.0;
	for (size_t biome = 0; biome < biomes.size(); ++biome) {
		const Seen &seen = biomes[biome];
		const bool border = biome == scene::PLANET_BIOMES;
		const BiomeWood wood = border ? BiomeWood{WoodStand::Copses} : BiomeWoods()[biome];
		const double cover = seen.Under / seen.Points, told = seen.Told / seen.Points;
		const auto is = static_cast<float>(1.0 / std::max(seen.Under, 1.0)),
				   looked = static_cast<float>(1.0 / std::max(seen.Looked, 1.0)),
				   said = static_cast<float>(1.0 / std::max(seen.Told, 1e-6));
		INFO(
			(border ? "Where biomes meet" : scene::PlanetBiomeTable()[biome].Name)
			<< ": " << seen.Places << " places, under crowns " << cover << ", told " << told << ". Crowns "
			<< seen.Is.CrownWidth * is << " m wide, told " << seen.Said.CrownWidth * said << ", "
			<< seen.Is.Height * is << " m high, told " << seen.Said.Height * said << ", colour "
			<< seen.Leaves.R * looked << " " << seen.Leaves.G * looked << " " << seen.Leaves.B * looked
			<< ", from afar " << seen.Far.R * looked << " " << seen.Far.G * looked << " "
			<< seen.Far.B * looked << ", apart " << std::sqrt(seen.ByGrove * double(looked)) << " by grove, "
			<< std::sqrt(seen.ByMean * double(looked)) << " by the mean"
		);
		CHECK(seen.Places > 4);
		CHECK(std::abs(cover - told) < 0.08);
		// The woods of the dry tropics have light crowns, and what is a tree in tundra stands where
		// the next wood begins.
		const bool light = biome == size_t(scene::PlanetBiome::DryTropicalForest);
		if (wood.Stands == WoodStand::Closed) CHECK(cover > (light ? 0.25 : 0.5));
		if (wood.Stands == WoodStand::None) CHECK(cover < 0.08);
		if (wood.Stands == WoodStand::Thin || wood.Stands == WoodStand::Copses) CHECK(cover < 0.4);
		if (wood.Stands == WoodStand::None) continue;
		CHECK(seen.Under >= CROWNS);
		CHECK(std::abs(seen.Is.CrownWidth * is / (seen.Said.CrownWidth * said) - 1.0f) < 0.2f);
		CHECK(std::abs(seen.Is.Height * is / (seen.Said.Height * said) - 1.0f) < 0.2f);
		const core::Color3 leaves = EncodedColour(seen.Leaves * looked),
						   afar = EncodedColour(seen.Far * looked);
		CHECK(std::abs(leaves.R - afar.R) < 0.06f);
		CHECK(std::abs(leaves.G - afar.G) < 0.06f);
		CHECK(std::abs(leaves.B - afar.B) < 0.06f);
		byGrove += seen.ByGrove;
		byMean += seen.ByMean;
	}
	// A grove from afar is one of the same trees.
	CAPTURE(byGrove, byMean);
	CHECK(byGrove < 0.75 * byMean);
}

// The far crowns of a hill end where its trees do, so the slope is held against trees that stand as well.
TEST_CASE("a closed wood of a planet thins out on steep land as PlanetWoods says, and is gone from cliffs") {
	scene::TerrainPlanet planet = Ball::Bare();
	planet.Seed = 4;
	planet.Temperature = 14.0f;
	planet.HasSea = true;
	planet.Relief = 30000.0f;
	Ball ball(Ball::Near(), planet);
	const GeneratedGround ground{{}, ball.Ground()};
	const RoundCells cells(ground.Smooth->Round);
	const PlanetSpecies species = PlanetSpeciesOf(ball.World, Ball::Near());
	const scene::PlanetGround &land = *ground.Smooth->Round->Bodies()[0].Land;
	const PlacementSettings settings;
	const auto demands = DemandOf(species.Recipes, settings.Density, false);
	PlanetWoods woods(settings.Seed);

	struct Band {
		float From, To;
		double Points = 0.0, Under = 0.0, Told = 0.0;
		// The linear colour of the crowns, and what the table has for steep land and for the whole wood.
		core::Color3 Leaves{0.0f, 0.0f, 0.0f}, Steep{0.0f, 0.0f, 0.0f}, All{0.0f, 0.0f, 0.0f};
	};
	const std::atomic<bool> cancelled{false};
	const std::shared_ptr<const scene::FarWoods> far =
		MakeFarWoods(species.Recipes, species.Biomes, settings, {56.0f, 160.0f, 1600.0f}, cancelled);
	const std::vector<core::Color3> looks = LooksOf(species.Recipes, settings);
	std::array<Band, 3> bands{{{0.0f, 27.0f}, {38.0f, 46.0f}, {52.0f, 90.0f}}};
	constexpr int SHIFT = 3, POINTS = 14, PLACES = 260;
	int places = 0;
	for (uint64_t draw = 0; draw < 400000 && places < PLACES; ++draw) {
		const auto axis = [&](uint64_t which) {
			return double(core::math::noise::Mix(draw * 3 + which) >> 11) / 4503599627370496.0 - 1.0;
		};
		const PlanetPlace way = Unit({axis(0), axis(1), axis(2)});
		const double high = land.HeightAt(way);
		if (high < 0.3) continue;
		const scene::PlanetBiomeShares shares = scene::PlanetBiomesAt(land, way, high);
		const size_t most = size_t(std::ranges::max_element(shares) - shares.begin());
		if (BiomeWoods()[most].Stands != WoodStand::Closed || shares[most] < 0.8f) continue;
		// Steep places are few, and only those are worth the trees.
		constexpr double STEP = 2.0e-5;
		double steep = 0.0;
		for (int which = 0; which < 3; ++which) {
			PlanetPlace beside = way;
			beside[size_t(which)] += STEP;
			beside = Unit(beside);
			const double apart = std::sqrt(SquaredBetween(beside, way)) * RADIUS;
			if (apart > 1.0) steep = std::max(steep, std::abs(land.HeightAt(beside) - high) / apart);
		}
		if (steep < 0.45) continue;
		++places;

		const scene::PlanetFacePlace place = scene::PlanetFaceAt(way);
		const double side = double(cells.Side({}) >> SHIFT);
		const ChunkKey key{int64_t(place.Across * side), int64_t(place.Down * side), int32_t(place.Face)};
		RoundSoil soil(ground, cells, settings.Zero, true);
		std::vector<PlantInstance> plants;
		float altitude = 0.0f;
		PlaceRoundPlants(
			species.Recipes, species.Biomes, settings, soil, demands, key, SHIFT, plants, altitude, false
		);
		std::erase_if(plants, [](const PlantInstance &plant) { return plant.Layer != Stratum::Canopy; });
		std::vector<PlanetPlace> feet;
		for (const PlantInstance &plant : plants) {
			feet.push_back(Unit({plant.Position.X, plant.Position.Y, plant.Position.Z}));
			for (double &at : feet.back())
				at *= RADIUS;
		}
		const auto footAt = [&](double across, double down) {
			PlanetPlace foot = cells.WayIn(key, SHIFT, across, down);
			for (double &at : foot)
				at *= RADIUS;
			return foot;
		};
		for (int z = 1; z < POINTS - 1; ++z)
			for (int x = 1; x < POINTS - 1; ++x) {
				const PlanetPlace foot = footAt((x + 0.5) / POINTS, (z + 0.5) / POINTS), here = Unit(foot),
								  beside = footAt((x + 1.0) / POINTS, (z + 0.5) / POINTS),
								  below = footAt((x + 0.5) / POINTS, (z + 1.0) / POINTS);
				const double height = land.HeightAt(here);
				const double rise = std::hypot(
					(land.HeightAt(Unit(beside)) - height) / std::sqrt(SquaredBetween(beside, foot)),
					(land.HeightAt(Unit(below)) - height) / std::sqrt(SquaredBetween(below, foot))
				);
				const float slope = static_cast<float>(std::atan(rise) * 180.0 / std::numbers::pi);
				const auto band = std::ranges::find_if(bands, [&](const Band &one) {
					return slope >= one.From && slope < one.To;
				});
				if (band == bands.end()) continue;
				++band->Points;
				band->Told += woods
								  .At(scene::PlanetBiomesAt(land, here, height),
									  foot,
									  slope,
									  scene::PlanetOverWaterAt(land, here, height))
								  .Cover;
				const PlantInstance *top = nullptr;
				float topmost = 0.0f;
				for (size_t index = 0; index < plants.size(); ++index) {
					const PlantInstance &plant = plants[index];
					const SpeciesRecipe &recipe = species.Recipes[plant.Species];
					const double crown = CrownRadius(recipe, plant.Variant, plant.Scale);
					if (SquaredBetween(feet[index], foot) > crown * crown) continue;
					if (top != nullptr && recipe.Height * plant.Scale <= topmost) continue;
					top = &plant;
					topmost = recipe.Height * plant.Scale;
				}
				if (top == nullptr) continue;
				++band->Under;
				band->Leaves = band->Leaves +
							   SeenLeaves(species.Recipes[top->Species]) * top->Tint * looks[top->Species];
				band->Steep =
					band->Steep + LeavesFromAfar(*far, land, here, height, scene::FarWoods::PAGES - 2);
				band->All = band->All + LeavesFromAfar(*far, land, here, height, 1);
			}
	}
	for (const Band &band : bands) {
		INFO(
			band.From << " to " << band.To << " degrees: " << band.Points << " points, under crowns "
					  << band.Under / band.Points << ", told " << band.Told / band.Points
		);
		CHECK(band.Points > 100.0);
		CHECK(std::abs(band.Under - band.Told) / band.Points < 0.08);
	}
	// Few kinds stand on steep land, and the table knows which.
	const auto offBy = [&](const core::Color3 &told, const Band &band) {
		const auto one = static_cast<float>(1.0 / band.Under);
		const core::Color3 is = EncodedColour(band.Leaves * one), said = EncodedColour(told * one);
		return std::max({std::abs(is.R - said.R), std::abs(is.G - said.G), std::abs(is.B - said.B)});
	};
	CAPTURE(offBy(bands[1].Steep, bands[1]), offBy(bands[1].All, bands[1]), offBy(bands[0].All, bands[0]));
	CHECK(offBy(bands[1].Steep, bands[1]) < 0.045f);
	CHECK(offBy(bands[1].Steep, bands[1]) < 0.6f * offBy(bands[1].All, bands[1]));
	CHECK(offBy(bands[0].All, bands[0]) < 0.03f);
	CHECK(bands[0].Under / bands[0].Points > 0.5);
	CHECK(bands[2].Under / bands[2].Points < 0.15);
}

TEST_CASE(
	"low woody plants of a planet have the colour of their ground and stand in groups with gaps between"
) {
	scene::TerrainPlanet planet = Ball::Bare();
	planet.Seed = 4;
	planet.Temperature = 14.0f;
	planet.HasSea = true;
	VegetationLayer layer = Ball::Near();
	layer.Invented = 0.5f;
	Ball ball(layer, planet);
	const GeneratedGround ground{{}, ball.Ground()};
	const RoundCells cells(ground.Smooth->Round);
	const PlanetSpecies species = PlanetSpeciesOf(ball.World, layer);
	const scene::PlanetGround &land = *ground.Smooth->Round->Bodies()[0].Land;
	PlacementSettings settings;
	settings.Density = 1.5f;
	const auto demands = DemandOf(species.Recipes, settings.Density, false);

	// In sRGB, the channel that differs most.
	const auto apart = [](const core::Color3 &one, const core::Color3 &other) {
		const core::Color3 a = EncodedColour(one), b = EncodedColour(other);
		return std::max({std::abs(a.R - b.R), std::abs(a.G - b.G), std::abs(a.B - b.B)});
	};
	struct Seen {
		int Places = 0;
		size_t Plants = 0, Odd = 0;
		// Square metres inside the outlines of the plants.
		double Outlines = 0.0;
		// Of plants in cells of 16 m, and of the squares of those numbers about the mean of their place.
		double Cells = 0.0, Spread = 0.0;
	};
	std::array<Seen, scene::PLANET_BIOMES> biomes{};
	constexpr int SHIFT = 3, ACROSS = 1 << SHIFT, PLACES = 6;
	for (uint64_t draw = 0; draw < 20000; ++draw) {
		const auto axis = [&](uint64_t which) {
			return double(core::math::noise::Mix(draw * 3 + which) >> 11) / 4503599627370496.0 - 1.0;
		};
		const PlanetPlace way = Unit({axis(0), axis(1), axis(2)});
		const double high = land.HeightAt(way);
		if (high < 0.3) continue;
		const scene::PlanetBiomeShares shares = scene::PlanetBiomesAt(land, way, high);
		const size_t biome = size_t(std::ranges::max_element(shares) - shares.begin());
		Seen &seen = biomes[biome];
		if (shares[biome] < 0.5f || seen.Places >= PLACES) continue;
		++seen.Places;
		const scene::PlanetFacePlace place = scene::PlanetFaceAt(way);
		const double side = double(cells.Side({}) >> SHIFT);
		const ChunkKey key{int64_t(place.Across * side), int64_t(place.Down * side), int32_t(place.Face)};
		RoundSoil soil(ground, cells, settings.Zero, true);
		std::vector<PlantInstance> plants;
		float altitude = 0.0f;
		PlaceRoundPlants(
			species.Recipes, species.Biomes, settings, soil, demands, key, SHIFT, plants, altitude, false
		);
		std::erase_if(plants, [](const PlantInstance &plant) { return plant.Layer != Stratum::Understory; });
		const scene::PlanetClimate climate = land.ClimateAt(way, high);
		ClimateSample sample;
		sample.Temperature = climate.Temperature;
		sample.Moisture = climate.Moisture;
		sample.Fertility = settings.Climate.Fertility;
		const core::Color3 soils = GroundColour(settings.Palette, sample, 1.0f, 0.0f);
		std::array<double, ACROSS * ACROSS> stood{};
		for (const PlantInstance &plant : plants) {
			++seen.Plants;
			const double radius = CrownRadius(species.Recipes[plant.Species], plant.Variant, plant.Scale);
			seen.Outlines += radius * radius * std::numbers::pi;
			if (apart(SeenLeaves(species.Recipes[plant.Species]) * plant.Tint, soils) > 0.2f) ++seen.Odd;
			const scene::PlanetFacePlace foot =
				scene::PlanetFaceAt(Unit({plant.Position.X, plant.Position.Y, plant.Position.Z}));
			const auto cell = [&](double at, int64_t first) {
				return std::clamp(int((at * side - double(first)) * ACROSS), 0, ACROSS - 1);
			};
			++stood[size_t(cell(foot.Down, key.Z) * ACROSS + cell(foot.Across, key.X))];
		}
		const double mean = double(plants.size()) / double(stood.size());
		for (const double number : stood) {
			seen.Cells += number;
			seen.Spread += (number - mean) * (number - mean);
		}
	}
	for (size_t biome = 0; biome < scene::PLANET_BIOMES; ++biome) {
		const Seen &seen = biomes[biome];
		// Placed without a thought for each other the squares would come to as much as the plants, and
		// set out evenly to less.
		const double grouped = seen.Spread / std::max(seen.Cells, 1.0);
		const double odd = double(seen.Odd) / double(std::max(seen.Plants, size_t(1)));
		INFO(
			scene::PlanetBiomeTable()[biome].Name
			<< ": " << seen.Plants << " low woody plants at " << seen.Places << " places, cover "
			<< seen.Outlines / (seen.Places * 128.0 * 128.0) << ", of another colour " << odd << ", grouped "
			<< grouped
		);
		CHECK(seen.Places > 3);
		if (seen.Plants >= 300) CHECK(odd < 0.2);
		// Under a roof they stand where light falls in.
		if (seen.Plants < 300 || BiomeWoods()[biome].Stands == WoodStand::Closed) continue;
		CHECK(grouped > 1.5);
	}
}

TEST_CASE("plants of flat worlds stay where they stood before there were planets") {
	// Species of its own, as the library's are drawn anew now and then.
	std::vector<SpeciesRecipe> species(3);
	for (size_t index = 0; index < species.size(); ++index) {
		SpeciesRecipe &recipe = species[index];
		recipe.Name = std::array{"First", "Second", "Third"}[index];
		recipe.Layer = static_cast<Stratum>(index);
		recipe.Spacing = std::array{5.0f, 2.0f, 0.5f}[index];
		recipe.Spread = std::array{3.0f, 1.0f, 0.2f}[index];
		recipe.Moisture = {0.2f, 0.4f, 0.8f, 1.0f};
		recipe.PatchStrength = 0.6f;
		recipe.SlopeAlign = 0.3f;
	}
	uint64_t hash = 1;
	size_t count = 0;
	for (const bool smooth : {false, true}) {
		GeneratedGround ground;
		ground.Recipe.Seed = 3;
		ground.Recipe.Generator = core::Name("Hills");
		ground.Recipe.VerticalExtent = 20.0f;
		ground.Recipe.Enabled = true;
		if (smooth) {
			ground.Smooth.emplace();
			ground.Smooth->Height = scene::FindTerrainGenerator(core::Name("Hills"));
			ground.Smooth->Seed = 5;
			ground.Smooth->VerticalExtent = 30.0f;
		}
		PlacementSettings settings;
		settings.Seed = 9;
		settings.Zero = {5120.0, -1024.0, -71680.0};
		const PlacementArea area{{-40.0f, 10.0f}, {40.0f, 90.0f}};
		const GatheredSites sites = GatherGenerated(
			ground, settings.Zero, area, DemandOf(species, settings.Density), settings.Seed, true
		);
		std::vector<PlantInstance> plants;
		PlacePlants(species, settings, {sites[0], sites[1], sites[2]}, area, plants);
		count += plants.size();
		for (const PlantInstance &plant : plants)
			for (const float value :
				 {plant.Position.X,
				  plant.Position.Y,
				  plant.Position.Z,
				  plant.Up.X,
				  plant.Up.Y,
				  plant.Up.Z,
				  plant.Turn,
				  plant.Scale})
				hash = core::math::noise::Mix(hash ^ std::bit_cast<uint32_t>(value));
	}
	CHECK(count > 5000);
	CHECK(hash == 0x88077025d7773e2bull);
}

TEST_CASE("plants of a planet stand where they stood before their rivals lay in bands") {
	// From blades a hand apart to a herb that wants eleven metres, so that bands of every width meet.
	std::vector<SpeciesRecipe> species(8);
	const std::array<float, 8> rooms{14.0f, 4.5f, 6.0f, 1.2f, 0.3f, 0.7f, 2.9f, 11.0f};
	const std::array<float, 8> shares{1.0f, 1.0f, 1.0f, 1.0f, 20.0f, 5.0f, 0.5f, 4.0f};
	for (size_t index = 0; index < species.size(); ++index) {
		SpeciesRecipe &recipe = species[index];
		recipe.Name = "Kind " + std::to_string(index);
		recipe.Layer = index < 2 ? Stratum::Canopy : index < 4 ? Stratum::Understory : Stratum::Ground;
		recipe.Spacing = rooms[index];
		recipe.Spread = rooms[index] * 0.4f;
		recipe.Abundance = shares[index];
		recipe.PatchStrength = 0.0f;
		recipe.Shade = 0.2f;
		recipe.Temperature = recipe.Moisture = recipe.Fertility = recipe.Slope = recipe.Light =
			recipe.WaterDistance = {-2e4f, -1.9e4f, 1.9e4f, 2e4f};
	}
	const std::vector<uint32_t> biomes(species.size());
	const auto land = scene::PlanetGround::Make(Ball::Bare(), nullptr);
	scene::PlanetSet planets;
	planets.Count = 1;
	planets.Bodies[0] = {{0.0, 0.0, 0.0}, Ball::Bare()};
	const std::vector<std::shared_ptr<const scene::PlanetGround>> lands{land};
	GeneratedGround ground;
	ground.Smooth.emplace();
	ground.Smooth->Round = scene::RoundGround::Make(planets, lands);
	ground.Smooth->Volume = std::make_shared<scene::TerrainVolume>();
	const RoundCells cells(ground.Smooth->Round);
	PlacementSettings settings;
	settings.Seed = 9;
	uint64_t hash = 1;
	size_t count = 0;
	std::array<size_t, 8> grown{};
	for (const int32_t face : {0, 3})
		for (int64_t column = 0; column < 12; ++column) {
			const ChunkKey key{cells.Side({}) / 2 + column, cells.Side({}) / 5, face};
			RoundSoil soil(ground, cells, settings.Zero, false);
			std::vector<PlantInstance> plants;
			float altitude = 0.0f;
			PlaceRoundPlants(
				species,
				biomes,
				settings,
				soil,
				DemandOf(species, settings.Density, true),
				key,
				0,
				plants,
				altitude,
				true
			);
			count += plants.size();
			for (const PlantInstance &plant : plants) {
				++grown[plant.Species];
				hash = core::math::noise::Mix(hash ^ plant.Key ^ plant.Species);
				hash = core::math::noise::Mix(hash ^ std::bit_cast<uint32_t>(plant.Scale));
			}
		}
	CHECK(count > 400);
	for (size_t kind = 0; kind < grown.size(); ++kind) {
		CAPTURE(kind, grown[kind]);
		CHECK(grown[kind] > 0);
	}
	CAPTURE(hash);
	CHECK(hash == 0x507155041173a834ull);
}

// Only two numbers cross the link, so each machine has to come to the same species, whatever other
// planets there are.
TEST_CASE("a planet grows trees of its own, the same ones on every machine and others for each seed") {
	VegetationLayer layer = Ball::Near();
	scene::TerrainPlanet planet = Ball::Bare();
	planet.Seed = 4;
	Ball client(layer, planet), server(layer, planet);
	const PlanetSpecies plain = PlanetSpeciesOf(client.World, layer);
	const std::array<uint32_t, 1> four{4};
	const PlanetSpecies nobody = PlanetSpeciesOf(client.World, layer, four);
	CHECK(nobody.Recipes == plain.Recipes);
	CHECK(nobody.Biomes == plain.Biomes);

	layer.Invented = 0.5f;
	layer.Strangeness = 0.1f;
	for (Ball *ball : {&client, &server})
		ball->World.Set(ball->Layer, layer);
	const PlanetSpecies alone = PlanetSpeciesOf(client.World, layer, four);
	const std::array<uint32_t, 4> many{9, 4, 4, 11};
	const PlanetSpecies among = PlanetSpeciesOf(client.World, layer, many);
	REQUIRE(alone.Biomes.size() == alone.Recipes.size());
	REQUIRE(among.Biomes.size() == among.Recipes.size() * many.size());
	const auto grownOn = [](const PlanetSpecies &species, size_t at) {
		std::vector<std::pair<SpeciesRecipe, uint32_t>> grown;
		const std::span<const uint32_t> row = species.On(at);
		for (size_t index = 0; index < row.size(); ++index)
			if (row[index] != NO_BIOME) grown.emplace_back(species.Recipes[index], row[index]);
		return grown;
	};
	const auto here = grownOn(alone, 0);
	const auto twin = grownOn(among, 2), other = grownOn(among, 0);
	// Another planet may have come upon a name first, and nothing else.
	const auto sameBut = [](const auto &a, const auto &b) {
		SpeciesRecipe named = b.first;
		named.Name = a.first.Name;
		return a.second == b.second && a.first == named && b.first.Name.starts_with(a.first.Name);
	};
	CHECK(std::ranges::equal(here, twin, sameBut));
	CHECK(std::ranges::equal(twin, grownOn(among, 1)));
	std::set<std::string> names;
	for (const SpeciesRecipe &recipe : among.Recipes)
		CHECK(names.insert(recipe.Name).second);

	// As many kinds of each stratum in every biome as before, and half of its trees are new.
	size_t strangers = 0, shared = 0;
	for (size_t biome = 0; biome < scene::PLANET_BIOMES; ++biome) {
		std::array<int, STRATUM_COUNT> before{}, now{};
		for (size_t index = 0; index < plain.Recipes.size(); ++index)
			before[size_t(plain.Recipes[index].Layer)] += int(plain.Biomes[index] >> biome & 1);
		for (const auto &[recipe, biomes] : here)
			now[size_t(recipe.Layer)] += int(biomes >> biome & 1);
		CHECK(now == before);
	}
	for (const auto &[recipe, biomes] : here) {
		if (FindBuiltInSpecies(recipe.Name) != nullptr) continue;
		if (recipe.Layer == Stratum::Canopy) ++strangers;
		for (const auto &[theirs, where] : other)
			if (theirs == recipe) ++shared;
	}
	CHECK(strangers >= 13);
	CHECK(shared == 0);
	// The sites of a planet stay where they are when another comes.
	for (const bool cover : {false, true}) {
		const auto a = DemandOf(plain.Recipes, 1.0f, cover), b = DemandOf(among.Recipes, 1.0f, cover);
		for (size_t stratum = 0; stratum < STRATUM_COUNT; ++stratum)
			CHECK(a[stratum].Spacing == b[stratum].Spacing);
	}

	size_t met = 0, solid = 0;
	const PlanetPlace way = Unit({0.4, -0.7, 0.2});
	client.LookAt(way);
	client.Settle();
	server.LookAt(way);
	server.Settle(VegetationRole::Colliders);
	const std::map<uint64_t, Ball::Trunk> trunks = client.Trunks(), others = server.Trunks();
	REQUIRE(trunks.size() > 10);
	// A server stands some further off as well.
	REQUIRE(trunks.size() <= others.size());
	for (const auto &[key, trunk] : trunks) {
		REQUIRE(others.contains(key));
		CHECK(trunk.At == others.at(key).At);
	}
	const Vector3 eye = client.World.Get<scene::Transform>(client.Eye)->Frame.Position;
	for (const PlantNear &plant : PlantsNear(client.World, eye, 40.0f, client.Layer, false)) {
		if (FindBuiltInSpecies(plant.Species) != nullptr) continue;
		++met;
		solid += trunks.contains(plant.Plant.Key) ? 1 : 0;
		SpeciesRecipe found;
		REQUIRE(FindSpecies(server.World, plant.Species, found));
	}
	CHECK(met > 20);
	CHECK(solid > 5);
}

// The renderer has places for 80 far pictures (`MAXIMUM_IMPOSTORS`), one for each individual of a tree or
// a shrub, and more than half of the land sees two biomes or three.
// Who travels leaves one biome's plants behind for the next. They stay for the way back, but no
// longer than half a minute and only so many bytes of them. A biome that needs more than that
// still gets all of its own.
TEST_CASE("plants left behind on a planet are kept up to a number of bytes") {
	const PlanetPlace way = Unit({0.3, 0.8, 0.5});
	Ball ball(Ball::Near());
	ball.LookAt(way);
	ball.Settle();
	const VegetationStats stood = StatsOf(ball.World, ball.Layer);
	REQUIRE(stood.Individuals > 4);
	REQUIRE(stood.MeshBytes > 0);
	const auto leave = [&] {
		ball.LookAt(way, 50'000.0);
		for (int tick = 0; tick < 4; ++tick)
			ball.Tick(VegetationRole::Presented);
		return StatsOf(ball.World, ball.Layer);
	};

	// All of them fit.
	ball.Budget.IdleBytes = stood.MeshBytes;
	const VegetationStats all = leave();
	CHECK(all.Trees + all.GroundPlants == 0);
	CHECK(all.Individuals == stood.Individuals);
	// For half a minute, also while nothing else happens.
	for (int tick = 0; tick < 1900; ++tick)
		ball.Tick(VegetationRole::Presented);
	CHECK(StatsOf(ball.World, ball.Layer).Individuals == 0);

	ball.Budget.IdleBytes = stood.MeshBytes / 2;
	ball.LookAt(way);
	ball.Settle();
	const VegetationStats half = leave();
	CHECK(half.MeshBytes <= stood.MeshBytes / 2);
	CHECK(half.MeshBytes > 0);

	// None may stay, and yet all it takes to stand a chunk come together.
	ball.Budget.IdleBytes = 0;
	ball.LookAt(way);
	ball.Settle();
	const VegetationStats again = StatsOf(ball.World, ball.Layer);
	CHECK(again.Trees == stood.Trees);
	CHECK(again.GroundPlants == stood.GroundPlants);
	CHECK(leave().MeshBytes == 0);
}

TEST_CASE("the far pictures of a biome and its neighbours have room, invented or not") {
	const Ball ball(Ball::Near());
	VegetationLayer layer = Ball::Near();
	layer.Strangeness = 0.1f;
	const std::array<uint32_t, 2> seeds{4, 21};
	for (const float invented : {0.0f, 0.5f, 1.0f}) {
		layer.Invented = invented;
		const PlanetSpecies all = PlanetSpeciesOf(ball.World, layer, seeds);
		for (size_t planet = 0; planet < seeds.size(); ++planet) {
			CAPTURE(invented, planet);
			const std::span<const uint32_t> row = all.On(planet);
			const std::vector<uint8_t> individuals = IndividualsOf(all.Recipes, row);
			REQUIRE(individuals.size() == all.Recipes.size());
			for (size_t biome = 0; biome < scene::PLANET_BIOMES; ++biome) {
				int looks = 0;
				for (size_t index = 0; index < row.size(); ++index)
					if (row[index] != NO_BIOME && (row[index] >> biome & 1) != 0 &&
						all.Recipes[index].Layer != Stratum::Ground)
						looks += individuals[index];
				CAPTURE(scene::PlanetBiomeTable()[biome].Name);
				CHECK(looks <= 26);
			}
		}
	}

	// A newcomer leaves no wider gap from crown to crown than the trees of its biome do, so a closed roof
	// stays closed, and only what stands one by one is rare enough to.
	const std::array<uint32_t, 4> many{4, 7, 21, 101};
	// No tree stands closer than sites do, however narrow it is.
	float closest = std::numeric_limits<float>::max();
	const auto loosest = [&](const PlanetSpecies &grown, size_t planet, size_t biome) {
		std::pair<float, float> gap{0.0f, 0.0f};
		for (size_t index = 0; index < grown.Recipes.size(); ++index) {
			const SpeciesRecipe &recipe = grown.Recipes[index];
			const uint32_t row = grown.On(planet)[index];
			if (row == NO_BIOME || (row >> biome & 1) == 0 || recipe.Layer != Stratum::Canopy) continue;
			if (recipe.Spacing > closest) gap.first = std::max(gap.first, recipe.Spacing / recipe.Spread);
			if (recipe.Spacing >= GIANT_SPACING) gap.second = std::max(gap.second, recipe.Abundance);
		}
		return gap;
	};
	layer.Invented = 0.0f;
	const PlanetSpecies native = PlanetSpeciesOf(ball.World, layer, many);
	for (const SpeciesRecipe &recipe : native.Recipes)
		if (recipe.Layer == Stratum::Canopy) closest = std::min(closest, recipe.Spacing);
	layer.Invented = 1.0f;
	const PlanetSpecies strange = PlanetSpeciesOf(ball.World, layer, many);
	for (size_t planet = 0; planet < many.size(); ++planet)
		for (size_t biome = 0; biome < scene::PLANET_BIOMES; ++biome) {
			const std::string_view name = scene::PlanetBiomeTable()[biome].Name;
			if (name.find("Forest") == std::string_view::npos) continue;
			CAPTURE(name, many[planet]);
			const auto [gap, common] = loosest(strange, planet, biome);
			const auto [most, rare] = loosest(native, planet, biome);
			CHECK(gap <= most * 1.05f);
			CHECK(common <= rare);
		}

	// Whoever asks for fewer gets a wood as old, with a young tree and a grown one in it.
	SpeciesRecipe tree;
	const auto ages = [&](uint32_t individuals) {
		std::set<uint8_t> met;
		float sum = 0.0f;
		constexpr int DRAWS = 1200;
		for (int draw = 0; draw < DRAWS; ++draw) {
			const uint8_t variant = IndividualOf(individuals, (float(draw) + 0.5f) / float(DRAWS));
			CHECK(variant < PLANT_VARIANTS);
			met.insert(variant);
			sum += VariantAge(tree, variant);
		}
		CHECK(met.size() == individuals);
		return sum / float(DRAWS);
	};
	const float all = ages(PLANT_VARIANTS);
	for (const uint32_t fewer : {2u, 3u, 4u})
		CHECK(std::abs(ages(fewer) - all) < 0.02f);
}

TEST_CASE("ground of a planet says where its low plants have not come yet, also to an eye that comes back") {
	VegetationLayer layer = Ball::Near();
	layer.FarDistance = 200.0f;
	Ball ball(layer);
	const PlanetPlace home = Unit({0.2, 0.3, 1.0}), away = Unit({0.5, 0.3, 1.0});
	// The square under the eye, or null for one that has all its plants.
	const auto under = [&]() -> const scene::BareSquare * {
		const auto *const shown = ball.World.Resource<scene::FarWoodsShown>();
		REQUIRE(shown != nullptr);
		REQUIRE(shown->Woods != nullptr);
		if (shown->Bare == nullptr) return nullptr;
		const Vector3 eye = ball.World.Get<scene::Transform>(ball.Eye)->Frame.Position;
		const world::WorldPoint at = world::WorldPointOf(ball.World, eye);
		PlanetPlace foot = Unit({at.X, at.Y, at.Z});
		for (double &axis : foot)
			axis *= RADIUS;
		for (const scene::BareSquare &square : *shown->Bare)
			if (SquaredBetween(square.Middle, foot) < 2.0 * square.Half * square.Half) return &square;
		return nullptr;
	};
	ball.LookAt(Unit({-1.0, 0.3, 0.0}));
	ball.AwaitWoods();
	for (const PlanetPlace &way : {home, away, home}) {
		ball.LookAt(way);
		ball.Tick(VegetationRole::Presented);
		const scene::BareSquare *square = under();
		REQUIRE(square != nullptr);
		CHECK(square->Grass == 1.0f);
		CHECK(square->Shrubs == 1.0f);
		// Its paint goes step by step once the plants are drawn, and none is left at the end.
		float last = 1.0f;
		int steps = 0;
		for (int tick = 0; tick < 20'000 && last > 0.0f; ++tick) {
			ball.Tick(VegetationRole::Presented);
			square = under();
			const float now = square != nullptr ? square->Grass : 0.0f;
			REQUIRE(now <= last);
			REQUIRE(last - now < 0.11f);
			steps += now < last ? 1 : 0;
			last = now;
			std::this_thread::sleep_for(std::chrono::microseconds(200));
		}
		CHECK(last == 0.0f);
		CHECK(steps > 5);
		ball.Settle();
		for (int tick = 0; tick < 200; ++tick)
			ball.Tick(VegetationRole::Presented);
		CHECK(ball.World.Resource<scene::FarWoodsShown>()->Bare == nullptr);
	}
	// A server draws nothing, so nothing is missing there.
	Ball server(layer);
	server.LookAt(home);
	server.Tick(VegetationRole::Colliders);
	const auto *const shown = server.World.Resource<scene::FarWoodsShown>();
	CHECK((shown == nullptr || (shown->Woods == nullptr && shown->Bare == nullptr)));
}

TEST_CASE(
	"whoever draws the woods of a planet from afar is told what was cleared wide, wherever the origin is"
) {
	VegetationLayer layer = Ball::Near();
	layer.FarDistance = 200.0f;
	Ball ball(layer);
	const PlanetPlace home = Unit({0.2, 0.3, 1.0}), beside = Unit({0.21, 0.3, 1.0});
	ball.LookAt(home);
	ball.AwaitWoods();
	const auto told = [&] {
		for (int tick = 0; tick < 3; ++tick)
			ball.Tick(VegetationRole::Presented);
		const auto *const shown = ball.World.Resource<scene::FarWoodsShown>();
		REQUIRE(shown != nullptr);
		return shown->Cleared != nullptr ? *shown->Cleared : std::vector<scene::ClearedPlace>{};
	};
	const Vector3 here = ball.World.Get<scene::Transform>(ball.Eye)->Frame.Position;
	const world::WorldPoint stood = world::WorldPointOf(ball.World, here);
	const PlanetPlace foot{stood.X, stood.Y, stood.Z};
	const Vector3 up{float(home[0]), float(home[1]), float(home[2])};
	const Vector3 right = up.Cross({0.0f, 1.0f, 0.0f}).Unit(), on = right.Cross(up);
	CHECK(told().empty());
	// A tree here and there is not seen from so far.
	REQUIRE(ClearVegetation(ball.World, ball.Layer, here + right * 300.0f, 1.5f));
	REQUIRE(ClearVegetation(ball.World, ball.Layer, here + right * 340.0f, 1.5f));
	REQUIRE(ClearVegetation(ball.World, ball.Layer, here + right * 320.0f + on * 40.0f, 6.0f));
	CHECK(told().empty());
	REQUIRE(ClearVegetation(ball.World, ball.Layer, here, 20.0f));
	std::vector<scene::ClearedPlace> places = told();
	REQUIRE(places.size() == 1);
	CHECK(places[0].Radius == 20.0f);
	CHECK(std::sqrt(SquaredBetween(places[0].Middle, foot)) < 0.05);
	// The origin goes and the place stays, before anybody asks and after.
	ball.LookAt(beside);
	places = told();
	REQUIRE(places.size() == 1);
	CHECK(std::sqrt(SquaredBetween(places[0].Middle, foot)) < 0.05);

	// A field where one tree after the other was felled is told by places that cover it and little else.
	constexpr float WIDE = 60.0f, LONG = 25.0f, APART = 5.0f;
	const Vector3 field = ball.World.Get<scene::Transform>(ball.Eye)->Frame.Position;
	for (float x = -WIDE; x <= WIDE; x += APART)
		for (float y = -LONG; y <= LONG; y += APART) {
			const float odd = std::fmod(x * 0.37f + y * 0.61f, 1.0f);
			REQUIRE(
				ClearVegetation(ball.World, ball.Layer, field + right * (x + odd) + on * (y - odd), 1.5f)
			);
		}
	places = told();
	CHECK(places.size() > 2);
	CHECK(places.size() < 20);
	int inside = 0, covered = 0, outside = 0;
	for (float x = -WIDE - 40.0f; x <= WIDE + 40.0f; x += 2.0f)
		for (float y = -LONG - 40.0f; y <= LONG + 40.0f; y += 2.0f) {
			const world::WorldPoint at = world::WorldPointOf(ball.World, field + right * x + on * y);
			const bool open = std::ranges::any_of(places, [&](const scene::ClearedPlace &place) {
				return SquaredBetween(place.Middle, {at.X, at.Y, at.Z}) < double(place.Radius * place.Radius);
			});
			const float past = std::max(std::abs(x) - WIDE, std::abs(y) - LONG);
			inside += past < 0.0f ? 1 : 0;
			covered += past < 0.0f && open ? 1 : 0;
			outside += past > 8.0f && open ? 1 : 0;
		}
	INFO(covered << " of " << inside << " places of the field are open, in " << places.size() << " rounds");
	CHECK(double(covered) > 0.6 * double(inside));
	CHECK(outside == 0);

	// All of them stand again.
	RestoreVegetation(ball.World, ball.Layer);
	CHECK(told().empty());
}

TEST_CASE("each planet has its own woods and shrubs from afar, and no tick has to make them") {
	VegetationLayer layer = Ball::Near();
	layer.FarDistance = 200.0f;
	layer.Invented = 0.5f;
	layer.Strangeness = 0.1f;
	layer.CrownShade = 0.3f;
	scene::TerrainPlanet planet = Ball::Bare();
	planet.Seed = 4;
	const Workers workers(2);
	using Texel = std::array<uint8_t, 4>;
	constexpr size_t TABLE = scene::FarWoods::PAGE * scene::FarWoods::PAGES;
	const PlanetPlace way = Unit({0.2, 0.3, 1.0});
	// The table of each planet, by its seed.
	const auto tablesOf = [&](std::vector<uint32_t> seeds) {
		planet.Seed = seeds[0];
		Ball ball(layer, planet);
		for (size_t index = 1; index < seeds.size(); ++index) {
			scene::TerrainPlanet other = planet;
			other.Seed = seeds[index];
			other.Position = Vector3(float(index) * 20.0f * float(RADIUS), 0.0f, 0.0f);
			const ecs::Entity body =
				ball.World.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")), "Other");
			*ball.World.GetMutable<scene::TerrainPlanet>(body) = other;
			ball.World.SetParent(body, scene::TerrainInstanceOf(ball.World));
		}
		const std::span<const scene::RoundGround::Body> bodies = ball.Ground().Round->Bodies();
		REQUIRE(bodies.size() == seeds.size());
		const uint64_t made = FarWoodsMadeHere();
		ball.LookAt(way);
		const std::shared_ptr<const scene::FarWoods> woods = ball.AwaitWoods();
		REQUIRE(woods->Planets == bodies.size());
		CHECK(woods->Shade == layer.CrownShade);
		REQUIRE(woods->Pages->size() == TABLE * bodies.size());
		// Who flies to another planet finds the same ones there.
		if (seeds.size() > 1) {
			scene::Transform *const eye = ball.World.GetMutable<scene::Transform>(ball.Eye);
			eye->Frame.Position = eye->Frame.Position + Vector3(20.0f * float(RADIUS), 0.0f, 0.0f);
			for (int tick = 0; tick < 5; ++tick)
				ball.Tick(VegetationRole::Presented);
			CHECK(ball.World.Resource<scene::FarWoodsShown>()->Woods == woods);
		}
		CHECK(FarWoodsMadeHere() == made);
		std::map<uint32_t, std::vector<Texel>> tables;
		for (size_t index = 0; index < bodies.size(); ++index) {
			const auto first = woods->Pages->begin() + ptrdiff_t(TABLE * index);
			tables[uint32_t(bodies[index].Land->Planet().Seed)] = {first, first + ptrdiff_t(TABLE)};
		}
		return tables;
	};
	const auto among = tablesOf({4, 9, 11});
	REQUIRE(among.size() == 3);
	// Compared first, for no one could read a table that is printed.
	const bool unlike = among.at(4) != among.at(9) && among.at(9) != among.at(11);
	CHECK(unlike);
	for (const uint32_t seed : {4u, 9u}) {
		const bool same = tablesOf({seed}).at(seed) == among.at(seed);
		CAPTURE(seed);
		CHECK(same);
	}
}

TEST_CASE("shrubs and ground cover of a planet stand as LowPlants tells it to whoever draws them from afar") {
	scene::TerrainPlanet planet = Ball::Bare();
	planet.Seed = 4;
	planet.Temperature = 14.0f;
	planet.HasSea = true;
	Ball ball(Ball::Near(), planet);
	const GeneratedGround ground{{}, ball.Ground()};
	const RoundCells cells(ground.Smooth->Round);
	const PlanetSpecies species = PlanetSpeciesOf(ball.World, Ball::Near());
	const scene::PlanetGround &land = *ground.Smooth->Round->Bodies()[0].Land;
	const PlacementSettings settings;
	const LowPlants low(species.Recipes, species.Biomes, settings);
	const PlanetWoods woods(settings.Seed);
	const scene::WoodShift shift = scene::WoodShiftOf(settings.Seed);
	struct Seen {
		int Places = 0;
		double Points = 0.0, Under = 0.0, Told = 0.0;
	};
	// Nothing grows on ice, so there is nothing to draw from afar.
	scene::PlanetBiomeShares ice{};
	ice[size_t(scene::PlanetBiome::Ice)] = 1.0f;
	for (const Stratum stratum : {Stratum::Understory, Stratum::Ground})
		for (const float warmth : {-40.0f, -18.0f, -5.0f}) {
			const LowStand told = low.At(stratum, ice, {warmth, 0.5f, 0.5f}, 100.0f);
			CHECK(told.Cover == 0.0f);
			CHECK(told.Hides == 0.0f);
		}
	for (const Stratum stratum : {Stratum::Understory, Stratum::Ground}) {
		const bool cover = stratum == Stratum::Ground;
		// Shrubs stand in thickets, so they need more ground than grass.
		const int squares = cover ? 0 : 3, points = cover ? 16 : 48, places = cover ? 12 : 16;
		// Crowns of the next square would hang in at the rim.
		const int rim = cover ? 1 : 10;
		const auto demands = DemandOf(species.Recipes, settings.Density, cover);
		// Ground cover also at the edge of the water, where only reeds and sedge stand.
		constexpr size_t EDGE = scene::PLANET_BIOMES;
		std::array<Seen, EDGE + 1> biomes{};
		for (uint64_t draw = 0; draw < 200000; ++draw) {
			const auto axis = [&](uint64_t which) {
				return double(core::math::noise::Mix(draw * 3 + which) >> 11) / 4503599627370496.0 - 1.0;
			};
			const PlanetPlace way = Unit({axis(0), axis(1), axis(2)});
			const double high = land.HeightAt(way);
			const bool wet = high < 4.0;
			if (wet && (!cover || std::abs(high) > 0.35)) continue;
			const scene::PlanetBiomeShares shares = scene::PlanetBiomesAt(land, way, high);
			const size_t biome = size_t(std::ranges::max_element(shares) - shares.begin());
			Seen &seen = biomes[wet ? EDGE : biome];
			if (seen.Places >= places ||
				(wet ? low.At(stratum, shares, land.ClimateAt(way, high), 0.2f).Hides < 0.05f
					 : shares[biome] < 0.6f))
				continue;
			++seen.Places;
			const scene::PlanetFacePlace place = scene::PlanetFaceAt(way);
			const double side = double(cells.Side({}) >> squares);
			const ChunkKey key{int64_t(place.Across * side), int64_t(place.Down * side), int32_t(place.Face)};
			RoundSoil soil(ground, cells, settings.Zero, true);
			std::vector<PlantInstance> plants;
			float altitude = 0.0f;
			PlaceRoundPlants(
				species.Recipes,
				species.Biomes,
				settings,
				soil,
				demands,
				key,
				squares,
				plants,
				altitude,
				cover
			);
			struct Outline {
				PlanetPlace Foot;
				double Square;
				bool Tree;
			};
			std::vector<Outline> outlines;
			for (const PlantInstance &plant : plants) {
				if (plant.Layer != stratum && plant.Layer != Stratum::Canopy) continue;
				PlanetPlace foot = Unit({plant.Position.X, plant.Position.Y, plant.Position.Z});
				for (double &at : foot)
					at *= RADIUS;
				const SpeciesRecipe &recipe = species.Recipes[plant.Species];
				const double crown = CrownRadius(recipe, plant.Variant, plant.Scale);
				const bool tree = plant.Layer == Stratum::Canopy;
				outlines.push_back({foot, crown * crown * (tree ? 1.33 : 1.0), tree});
			}
			for (int z = rim; z < points - rim; ++z)
				for (int x = rim; x < points - rim; ++x) {
					PlanetPlace foot = cells.WayIn(key, squares, (x + 0.5) / points, (z + 0.5) / points);
					for (double &at : foot)
						at *= RADIUS;
					bool shaded = false, under = false;
					for (const Outline &one : outlines)
						if ((one.Tree ? !shaded : !under) && SquaredBetween(one.Foot, foot) < one.Square)
							(one.Tree ? shaded : under) = true;
					// What is told is for the open.
					if (shaded) continue;
					const PlanetPlace here = Unit(foot);
					const double height = land.HeightAt(here);
					const auto thicket = [&](double by) {
						return double(scene::ThicketAt({foot[0] * by, foot[1] * by, foot[2] * by}, shift));
					};
					const scene::PlanetBiomeShares there = scene::PlanetBiomesAt(land, here, height);
					const double sand = there[size_t(scene::PlanetBiome::Desert)] * (1.0 - thicket(0.125));
					const float water = scene::PlanetOverWaterAt(land, here, height);
					const float strand = woods.StrandAt(there, foot, water);
					if (wet && std::abs(water) > 0.4f) continue;
					const LowStand told = low.At(stratum, there, land.ClimateAt(here, height), water);
					const double group =
						strand * (cover ? 1.0 - 0.88 * sand
										: (0.1 + 0.9 * thicket(1.0)) / 0.55 * (1.0 - sand) *
											  (1.0 - told.Bushes + told.Bushes * thicket(12.0) / 0.5));
					// Fewer tufts lie less over each other.
					const double stood = cover ? 1.0 - std::pow(1.0 - told.Cover, group) : told.Cover * group;
					++seen.Points;
					seen.Under += under ? 1.0 : 0.0;
					seen.Told += stood;
				}
		}
		for (size_t biome = 0; biome < biomes.size(); ++biome) {
			const Seen &seen = biomes[biome];
			if (seen.Places < places || seen.Points < 1000.0) continue;
			const double stands = seen.Under / seen.Points, told = seen.Told / seen.Points;
			INFO(
				(biome == EDGE ? "Water's edge" : scene::PlanetBiomeTable()[biome].Name)
				<< (cover ? ", ground cover: " : ", shrubs: ") << stands << " of the ground, told " << told
			);
			CHECK(std::abs(stands - told) < 0.05);
		}
		if (cover) CHECK(biomes[EDGE].Places == places);
	}
}
