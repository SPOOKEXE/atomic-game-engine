// The island demo without a picture: its ground is there without being stored, the sea lies
// round it, a wood grows on it, and its views still show the water they are named after.

#include "../ShippedMaterials.hpp"

#include <engine/core/Name.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/scene/terrain/RiverNetwork.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainLevels.hpp>
#include <engine/scene/terrain/TerrainSurface.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/vegetation/Layer.hpp>
#include <engine/vegetation/Streaming.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.examples.e2e.island")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scene.smoothterrain")
TEST_DEPENDS("engine.scripthost.vegetationservice")

namespace {
	namespace scene = engine::scene;
	namespace vegetation = engine::vegetation;

	// The height of the ground under a place, however high it is.
	std::optional<double> HeightAt(const scene::TerrainSnapshot &ground, double x, double z) {
		std::array<double, 3> hit{};
		if (!scene::TerrainHit(ground, {x, 6000.0, z}, {0.0f, -1.0f, 0.0f}, 12'000.0, hit))
			return std::nullopt;
		return hit[1];
	}
}

TEST_CASE("the island has mountains, a sea round it and a wood where the view is", "[examples][scene]") {
	const std::filesystem::path before = engine::core::Paths::Assets();
	engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
	engine::ecs::Store world("Island.luau");
	engine::ecs::Scheduler systems;
	engine::script::RuntimeLimits limits;
	limits.Role = engine::script::HostRole::OfBoth();
	std::string error;
	std::shared_ptr<engine::script::Runtime> running;
	const bool loaded = engine::examples::LoadScene(
		world, systems, engine::examples::ExamplePath("Island.luau"), error, &running, &limits
	);
	engine::core::Paths::SetAssetsOverride(before);
	INFO(error);
	REQUIRE(loaded);

	// A running game knows every component before its first tick, and stops at one it meets later.
	const size_t known = engine::ecs::Components::Count();
	(void)scene::StreamTerrain(world, 1);
	CHECK(engine::ecs::Components::Count() == known);

	// The ground is a recipe, so it is there tens of kilometres off without being stored.
	const auto ground = scene::TerrainSnapshotOf(world);
	double highest = -10'000.0;
	size_t land = 0, places = 0;
	for (int x = -100'000; x <= 100'000; x += 10'000)
		for (int z = -100'000; z <= 100'000; z += 10'000) {
			const auto height = HeightAt(ground, x, z);
			REQUIRE(height);
			highest = std::max(highest, *height);
			land += *height > 0.0;
			++places;
		}
	INFO("highest " << highest << " m, land " << land << " of " << places << " places");
	CHECK(highest > 1200.0);
	CHECK(land > 60);
	CHECK(land < places * 3 / 4);
	// The sea stands at zero and covers all of the rim.
	size_t seas = 0;
	world.Each<const scene::WaterBody>([&](engine::ecs::Entity, const scene::WaterBody &sea) {
		seas += sea.Enabled && sea.Shape == scene::WaterShape::Ocean;
	});
	CHECK(seas == 1);
	for (int along = -100'000; along <= 100'000; along += 10'000)
		for (const auto &[x, z] :
			 {std::pair{along, 100'000}, {along, -100'000}, {100'000, along}, {-100'000, along}})
			CHECK(HeightAt(ground, x, z).value_or(1.0) < 0.0);

	// The views are places, so a change of the recipe or of the rivers can leave them looking
	// at dry ground: then `client/DemoCameras/Island.client.luau` has to be set anew.
	REQUIRE(ground.Rivers != nullptr);
	const auto points = ground.Rivers->Points();
	const auto away = [](double x, double z, const auto &place) {
		return std::hypot(place.X - x, place.Z - z);
	};
	double pond = 1e9, river = 1e9, drop = 0.0;
	for (const scene::RiverPond &still : ground.Rivers->Ponds())
		pond = std::min(pond, away(3266.0, -18'566.0, still) - std::max(still.HalfX, still.HalfZ));
	for (const scene::RiverPoint &point : points)
		river = std::min(river, away(9803.0, -17'074.0, point) - point.Width / 2.0);
	for (const scene::RiverStretch &run : ground.Rivers->Stretches())
		for (uint32_t index = run.First; index + 1 < run.First + run.Count; ++index)
			if (away(3296.0, -18'423.0, points[index]) < 40.0)
				drop = std::max(drop, double(points[index].Y - points[index + 1].Y));
	INFO("pond " << pond << " m off, river " << river << " m off, fall of " << drop << " m");
	CHECK(pond < 60.0);
	CHECK(river < 60.0);
	CHECK(drop > 5.0);

	// From the bank to the fall no tree stands in the way, nor in the middle of the meadow.
	size_t between = 0;
	for (const auto &[x, z, toX, toZ] :
		 {std::array{9765.0, -17'170.0, 9803.0, -17'217.0}, {3312.0, -18'452.0, 3296.0, -18'423.0}})
		for (const double share : {0.0, 0.25, 0.5, 0.75, 1.0}) {
			const double overX = std::lerp(x, toX, share), overZ = std::lerp(z, toZ, share);
			for (const vegetation::PlantNear &plant : vegetation::PlantsNear(
					 world,
					 {float(overX), float(HeightAt(ground, overX, overZ).value_or(0.0)), float(overZ)},
					 4.0f,
					 engine::ecs::NULL_ENTITY,
					 false
				 ))
				between += plant.Height > 2.0f;
		}
	CHECK(between == 0);
	// Its stones are made after the camera is there, while the script sleeps.
	const auto stones = [&] {
		size_t count = 0;
		world.Each<const scene::Collider>([&](engine::ecs::Entity part, const scene::Collider &) {
			count += world.InstanceNameOf(part) == engine::core::Name("Stone");
		});
		return count;
	};
	for (int beat = 0; beat < 200 && stones() < 60; ++beat)
		REQUIRE(running->Heartbeat(1.0f / 60.0f));
	INFO(running->LastError() << " " << stones() << " stones");
	CHECK(stones() >= 60);

	// The wood on a meadow under the mountains: trees of more than one kind, each
	// with its foot on the ground.
	const auto meadow = HeightAt(ground, 3600.0, -17'600.0);
	REQUIRE(meadow);
	const std::vector<vegetation::PlantNear> plants =
		vegetation::PlantsNear(world, {3600.0f, float(*meadow), -17'600.0f}, 60.0f);
	std::set<std::string> kinds;
	size_t trees = 0, small = 0;
	double worst = 0.0;
	for (const vegetation::PlantNear &plant : plants) {
		kinds.insert(plant.Species);
		const bool tree = plant.Height > 4.0f;
		trees += tree;
		// Every tree, and one in a hundred of the small ones, of which there are many thousands.
		if (!tree && small++ % 100 != 0) continue;
		const auto foot = HeightAt(ground, plant.Plant.Position.X, plant.Plant.Position.Z);
		REQUIRE(foot);
		worst = std::max(worst, std::abs(*foot - double(plant.Plant.Position.Y)));
	}
	std::string named;
	for (const std::string &kind : kinds)
		named += kind + " ";
	INFO("meadow at " << *meadow << " m, " << named);
	INFO(
		plants.size() << " plants, " << trees << " trees, " << kinds.size() << " kinds, worst foot " << worst
	);
	CHECK(plants.size() > 500);
	CHECK(trees > 10);
	CHECK(kinds.size() >= 4);
	CHECK(worst < 0.6);

	// Far off the wood is only a layer of the ground. It lies where trees grow and nowhere
	// else, or a wood would be there from afar and gone near by.
	const std::vector<scene::TerrainLayer> layers = scene::TerrainLayersOf(world);
	const auto painted = [&](double height, float slope) {
		const auto range = [](double value, float least, float most, float blend) {
			const double low = std::clamp((value - least) / blend + 1.0, 0.0, 1.0);
			const double high = std::clamp((most - value) / blend + 1.0, 0.0, 1.0);
			return low * low * (3.0 - 2.0 * low) * high * high * (3.0 - 2.0 * high);
		};
		double most = 0.0;
		for (const scene::TerrainLayer &layer : layers)
			if (layer.From > 0.0f)
				most = std::max(
					most,
					range(slope, layer.MinimumSlope, layer.MaximumSlope, layer.SlopeBlend) *
						range(height, layer.MinimumHeight, layer.MaximumHeight, layer.HeightBlend)
				);
		return most;
	};
	const auto at = [&](double x, double z) -> std::optional<double> {
		const auto here = HeightAt(ground, x, z), east = HeightAt(ground, x + 2.0, z),
				   south = HeightAt(ground, x, z + 2.0);
		if (!here || !east || !south || *here < 1.0) return std::nullopt;
		const double rise = std::hypot(*east - *here, *south - *here) / 2.0;
		return painted(*here, float(std::atan(rise) * 180.0 / 3.14159265358979));
	};
	size_t covered = 0, wooded = 0, standing = 0, alone = 0;
	for (int index = 0; index < 26; ++index) {
		const double x = std::fmod(index * 0.754877666, 1.0) * 100'000.0 - 50'000.0;
		const double z = std::fmod(index * 0.569840291, 1.0) * 100'000.0 - 50'000.0;
		const auto share = at(x, z);
		if (!share) continue;
		const float height = float(*HeightAt(ground, x, z));
		size_t near = 0;
		for (const vegetation::PlantNear &plant : vegetation::PlantsNear(
				 world, {float(x), height, float(z)}, 12.0f, engine::ecs::NULL_ENTITY, false
			 )) {
			if (plant.Height < 4.0f) continue;
			++near;
			alone += at(plant.Plant.Position.X, plant.Plant.Position.Z).value_or(0.0) <= 0.0;
		}
		standing += near;
		covered += *share > 0.99;
		wooded += *share > 0.99 && near > 0;
	}
	INFO(
		covered << " places wholly under the layer, " << wooded << " with a tree in 12 m; " << standing
				<< " trees, " << alone << " where no layer lies"
	);
	CHECK(covered > 8);
	CHECK(wooded > covered * 9 / 10);
	CHECK(alone * 100 < standing * 2);

	// Five kinds of ground, and one for the stones on the banks, which are made while the script sleeps.
	auto materials = engine::examples::test::MaterialsOf(world);
	for (int beat = 0; beat < 200 && materials.size() < 6; ++beat) {
		REQUIRE(running->Heartbeat(1.0f / 60.0f));
		materials = engine::examples::test::MaterialsOf(world);
	}
	CHECK(materials.size() == 6);
	CHECK(engine::examples::test::NotShipped(materials) == std::vector<std::string>{});
}

// Somebody on foot by the pond, on the slopes round it that are too steep to stand on.
// They slide to where they can stand, and what they touch is what is drawn.
TEST_CASE("nobody hangs on the steep ground of the island", "[examples][scene][slow]") {
	const std::filesystem::path before = engine::core::Paths::Assets();
	engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
	engine::ecs::Store world("Island.luau");
	engine::ecs::Scheduler systems;
	engine::script::RuntimeLimits limits;
	limits.Role = engine::script::HostRole::OfServer();
	std::string error;
	engine::physics::PreparePhysicsWorld(world);
	const bool loaded = engine::examples::LoadScene(
		world, systems, engine::examples::ExamplePath("Island.luau"), error, nullptr, &limits
	);
	engine::core::Paths::SetAssetsOverride(before);
	INFO(error);
	REQUIRE(loaded);
	scene::RegisterTerrainSystem(systems);
	engine::physics::RegisterPhysicsSystems(systems);
	engine::physics::RegisterCharacterSystems(systems);

	const auto ground = scene::TerrainSnapshotOf(world);
	const auto footing = [&](double x, double z) {
		scene::TerrainFooting under;
		REQUIRE(scene::TerrainFootingAt(ground, x, z, under));
		return under;
	};
	// 55 to 62 degrees: too steep to stand on, and not a cliff.
	constexpr std::array<std::array<double, 2>, 4> steep{
		{{3227.0, -18'772.0}, {3312.0, -18'522.0}, {3297.0, -18'557.0}, {3282.0, -18'412.0}}
	};
	for (const auto &[x, z] : steep) {
		CHECK(footing(x, z).Normal.Y < 0.574f);
		CHECK(footing(x, z).Normal.Y > 0.42f);
	}

	scene::CharacterDesc desc;
	desc.Name = "Walker";
	desc.Frame = engine::core::CFrame({3262.0f, float(footing(3262.0, -18'572.0).Height) + 0.2f, -18'572.0f});
	const engine::ecs::Entity model = scene::MakeCharacter(world, desc);
	REQUIRE(scene::AddRosterCharacter(world, scene::AddPlayer(world, "Walker"), model));
	const engine::ecs::Entity root = world.Get<scene::Character>(model)->Root;
	const engine::ecs::Entity humanoid = world.Get<scene::Character>(model)->Humanoid;
	const std::array ignored{root};
	const uint32_t lease =
		scene::AcquireDriver(world, humanoid, scene::DriverKind::Script, engine::ecs::NULL_ENTITY);
	REQUIRE(lease != 0);

	// The ground that is drawn straight under a place, seen from behind the character.
	const auto drawn = [&](const engine::core::Vector3 &at) {
		const std::array<double, 2> heights = ground.Heights();
		std::vector<scene::TerrainChunkKey> keys;
		scene::SelectTerrainChunks(
			{at.X, at.Y + 6.0, at.Z + 12.0}, {ground.VoxelSize, 160'000.0, 3.0f, heights[0], heights[1]}, keys
		);
		double top = -1e9;
		for (const scene::TerrainChunkKey &key : keys) {
			const auto corner = scene::TerrainChunkCorner(key, ground.VoxelSize);
			const double side = double(ground.VoxelSize) * scene::TERRAIN_CHUNK_CELLS * (1 << key.Level);
			if (at.X < corner[0] || at.X >= corner[0] + side || at.Z < corner[2] ||
				at.Z >= corner[2] + side || std::abs(corner[1] + side / 2.0 - at.Y) > side * 1.5)
				continue;
			// Near by it is at full detail, as the collider is.
			CHECK(key.Level == 0);
			const auto surface =
				scene::MeshTerrainChunk(ground.Field(), key, scene::TerrainSurroundingsOf(keys, key));
			const double step = side / scene::TERRAIN_CHUNK_CELLS / scene::TERRAIN_VERTEX_STEPS;
			for (size_t index = 0; index + 2 < surface.Indices.size(); index += 3) {
				std::array<std::array<double, 3>, 3> corners{};
				for (size_t point = 0; point < 3; ++point)
					for (size_t axis = 0; axis < 3; ++axis)
						corners[point][axis] =
							corner[axis] +
							surface.Vertices[surface.Indices[index + point]].Position[axis] * step;
				const auto &[a, b, c] = corners;
				const double area = (b[0] - a[0]) * (c[2] - a[2]) - (c[0] - a[0]) * (b[2] - a[2]);
				if (std::abs(area) < 1e-9) continue;
				const double toB = ((at.X - a[0]) * (c[2] - a[2]) - (c[0] - a[0]) * (at.Z - a[2])) / area;
				const double toC = ((b[0] - a[0]) * (at.Z - a[2]) - (at.X - a[0]) * (b[2] - a[2])) / area;
				if (toB < 0.0 || toC < 0.0 || toB + toC > 1.0) continue;
				top = std::max(top, a[1] + toB * (b[1] - a[1]) + toC * (c[1] - a[1]));
			}
		}
		return top;
	};

	for (const auto &[x, z] : steep) {
		const double from = footing(x, z).Height;
		world.GetMutable<scene::Transform>(root)->Frame =
			engine::core::CFrame({float(x), float(from) + scene::CHARACTER_HEIGHT, float(z)});
		world.Set(root, scene::Motion{});
		for (int tick = 0; tick < 300; ++tick) {
			systems.Tick(world, 1.0f / 60.0f);
			if (tick % 30 != 20) continue;
			const engine::core::Vector3 at = world.Get<scene::Transform>(root)->Frame.Position;
			const auto solid = engine::physics::Raycast(
				world,
				engine::core::Ray(at, {0.0f, -1.0f, 0.0f}),
				20.0f,
				{.Ignore = ignored, .Purpose = engine::physics::QueryPurpose::Movement}
			);
			REQUIRE(solid);
			INFO("solid " << solid->Position.Y << " drawn " << drawn(at) << " at " << at.X << " " << at.Z);
			// A float has 0.03 mm at this height, and the ray's own search a few of them.
			CHECK(std::abs(solid->Position.Y - drawn(at)) < 0.002);
		}
		const engine::core::Vector3 at = world.Get<scene::Transform>(root)->Frame.Position;
		const scene::TerrainFooting under = footing(at.X, at.Z);
		// The round end of the capsule touches the slope beside its lowest point, so the
		// feet are above the ground there by more the steeper it is.
		const float feet = at.Y - 0.5f * scene::CHARACTER_HEIGHT - float(under.Height);
		const float gap = (feet + scene::R6_CAPSULE_RADIUS) * under.Normal.Y - scene::R6_CAPSULE_RADIUS;
		INFO("from " << x << " " << z << " down " << from - under.Height);
		INFO("feet over ground " << feet << " gap to the slope " << gap << " up " << under.Normal.Y);
		CHECK(world.Get<scene::Humanoid>(humanoid)->Grounded);
		CHECK(world.Get<scene::Motion>(root)->Linear.Magnitude() < 0.1f);
		CHECK(from - under.Height > 1.0);
		CHECK(std::abs(gap) < 0.1f);
		std::printf(
			"from %.0f %.0f down %.2f m, feet %.3f m over FindGround, %.3f m off a slope of %.1f degrees\n",
			x,
			z,
			from - under.Height,
			feet,
			gap,
			std::acos(under.Normal.Y) * 57.29578f
		);

		// Wherever it stopped, walking takes it away from there.
		float furthest = 0.0f;
		for (const engine::core::Vector3 &way :
			 {engine::core::Vector3{1.0f, 0.0f, 0.0f},
			  engine::core::Vector3{0.0f, 0.0f, 1.0f},
			  engine::core::Vector3{-1.0f, 0.0f, 0.0f},
			  engine::core::Vector3{0.0f, 0.0f, -1.0f}})
			for (int tick = 0; tick < 45; ++tick) {
				REQUIRE(scene::WriteIntent(world, humanoid, lease, way, false, {}));
				systems.Tick(world, 1.0f / 60.0f);
				const engine::core::Vector3 moved = world.Get<scene::Transform>(root)->Frame.Position - at;
				furthest = std::max(furthest, std::hypot(moved.X, moved.Z));
			}
		REQUIRE(scene::WriteIntent(world, humanoid, lease, {}, false, {}));
		INFO("walked " << furthest);
		CHECK(furthest > 3.0f);
	}
}
