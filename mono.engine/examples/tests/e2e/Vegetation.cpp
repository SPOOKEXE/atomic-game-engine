// The vegetation demos: plants stand on the paint and nowhere else, painting again
// changes what grows, and the climate noise chooses the species.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/SurfaceMasks.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/vegetation/Layer.hpp>
#include <engine/vegetation/Streaming.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.examples.e2e.vegetation")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scripthost.vegetationservice")

namespace {
	using engine::core::Name;
	using engine::core::Vector3;
	using engine::ecs::Entity;
	using engine::ecs::Store;
	namespace scene = engine::scene;
	namespace vegetation = engine::vegetation;

	struct StagedAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();
		StagedAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}
		~StagedAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	struct Demo {
		StagedAssets Assets;
		Store World;
		engine::ecs::Scheduler Systems;
		Entity Layer;

		explicit Demo(const char *script) : World(script) {
			engine::script::RuntimeLimits limits;
			limits.Role = engine::script::HostRole::OfBoth();
			std::string error;
			const bool loaded = engine::examples::LoadScene(
				World, Systems, engine::examples::ExamplePath(script), error, nullptr, &limits
			);
			INFO(error);
			REQUIRE(loaded);
			World.Each<const vegetation::VegetationLayer>(
				[&](Entity entity, const vegetation::VegetationLayer &) { Layer = entity; }
			);
			REQUIRE(Layer != engine::ecs::NULL_ENTITY);
		}

		std::vector<vegetation::PlantNear> Near(const Vector3 &position, float radius) {
			return vegetation::PlantsNear(World, position, radius, Layer, true);
		}
	};
}

TEST_CASE("the painted meadow grows on its paint and grows again", "[examples][scene][vegetation]") {
	Demo demo("PaintedMeadow.luau");
	const Name mask("Vegetation");
	const std::vector<Entity> painted = scene::PaintedSurfaces(demo.World, mask);
	REQUIRE(painted.size() == 1);
	const Entity hill = painted.front();

	const std::vector<vegetation::PlantNear> plants = demo.Near({-20.0f, 8.0f, 0.0f}, 16.0f);
	REQUIRE(plants.size() > 300);
	std::set<std::string> species;
	for (size_t at = 0; at < plants.size(); at += 11) {
		const auto &plant = plants[at];
		const auto ground = scene::ClosestSurface(demo.World, hill, plant.Plant.Position);
		REQUIRE(ground);
		CHECK((ground->Position - plant.Plant.Position).Magnitude() < 0.1f);
		CHECK(scene::SampleSurfaceMask(demo.World, hill, mask, plant.Plant.Position, ground->Normal) > 0.0f);
		species.insert(std::string(plant.Species));
	}
	CHECK(species.size() >= 4);

	// The far side of the hill was never painted. Painting it grows plants there,
	// and erasing it takes them away again.
	const auto place = scene::ClosestSurface(demo.World, hill, {46.0f, 2.0f, -20.0f});
	REQUIRE(place);
	REQUIRE(demo.Near(place->Position, 3.0f).empty());
	scene::MaskBrush brush;
	brush.Mask = mask;
	brush.Radius = 5.0f;
	brush.Hardness = 0.9f;
	brush.Strength = 1.0f;
	const scene::MaskStamp stamp{place->Position, place->Normal};
	REQUIRE(scene::PaintSurfaces(demo.World, brush, {&stamp, 1}, {}).Surfaces == 1);
	CHECK(demo.Near(place->Position, 3.0f).size() > 10);
	brush.Mode = scene::MaskBrushMode::Erase;
	REQUIRE(scene::PaintSurfaces(demo.World, brush, {&stamp, 1}, {}).Surfaces == 1);
	CHECK(demo.Near(place->Position, 3.0f).empty());
}

TEST_CASE("the climate noise chooses the species", "[examples][scene][vegetation]") {
	Demo demo("VegetationClimates.luau");
	Vector3 coldest;
	Vector3 hottest;
	float low = 1000.0f;
	float high = -1000.0f;
	for (int x = -100; x <= 100; x += 10)
		for (int z = -100; z <= 100; z += 10) {
			const Vector3 place{static_cast<float>(x), 0.0f, static_cast<float>(z)};
			const float warmth =
				vegetation::ClimateAt(demo.World, demo.Layer, place, {0.0f, 1.0f, 0.0f}).Temperature;
			if (warmth < low) {
				low = warmth;
				coldest = place;
			}
			if (warmth > high) {
				high = warmth;
				hottest = place;
			}
		}
	CHECK(high - low > 20.0f);
	const auto grown = [&](const Vector3 &place) {
		std::set<std::string> names;
		for (const auto &plant : demo.Near(place, 9.0f))
			names.insert(std::string(plant.Species));
		return names;
	};
	const std::set<std::string> cold = grown(coldest);
	const std::set<std::string> hot = grown(hottest);
	REQUIRE_FALSE(cold.empty());
	REQUIRE_FALSE(hot.empty());
	CHECK(cold != hot);
	for (const char *desert : {"Saguaro", "Barrel Cactus", "Acacia", "Palm"})
		CHECK_FALSE(cold.contains(desert));
	for (const char *northern : {"Spruce", "Birch", "Heather"})
		CHECK_FALSE(hot.contains(northern));
}

TEST_CASE("the mixed forest changes up its ridge", "[examples][scene][vegetation]") {
	Demo demo("MixedForest.luau");
	const auto trees = [&](const Vector3 &place) {
		std::multiset<std::string> names;
		for (const auto &plant : vegetation::PlantsNear(demo.World, place, 32.0f, demo.Layer, false))
			names.insert(std::string(plant.Species));
		return names;
	};
	const auto ridge = trees({0.0f, 34.0f, -74.0f});
	const auto valley = trees({0.0f, 0.0f, 42.0f});
	CHECK(ridge.size() > 8);
	CHECK(valley.size() > 8);
	CHECK(ridge.count("Spruce") * valley.size() > valley.count("Spruce") * ridge.size());
	// The glade was erased almost to nothing, so hardly a tree stands in it.
	const auto standing = [&](const Vector3 &place) {
		return vegetation::PlantsNear(demo.World, place, 9.0f, demo.Layer, false).size();
	};
	CHECK(standing({0.0f, 0.0f, 42.0f}) * 4 < standing({-60.0f, 0.0f, 42.0f}));
}

// Shade is what the sun does not reach, so under a sky nearly as bright as the sun there is none
// to see, whatever the shadow maps hold.
TEST_CASE("the light of the plant demos lets the shade of plants be seen", "[examples][scene][vegetation]") {
	for (const char *script : {"VegetationClimates.luau", "MixedForest.luau", "PaintedMeadow.luau"}) {
		INFO(script);
		Demo demo(script);
		const scene::WorldLighting light = scene::LightingOf(demo.World);
		const auto bright = [](const engine::core::Color3 &colour) {
			return 0.2126f * colour.R + 0.7152f * colour.G + 0.0722f * colour.B;
		};
		const float shade = bright(light.OutdoorAmbient) + bright(light.Ambient);
		INFO("the sun " << bright(light.Direct) << ", out of it " << shade);
		CHECK(bright(light.Direct) > 2.5f * shade);
		// The maps are too coarse for blades and leaves, so the picture shades those.
		CHECK(light.SunShadows.ContactLength >= 0.3f);
		CHECK(light.SunShadows.MicroShadows > 0.0f);
		CHECK(demo.World.Get<vegetation::VegetationLayer>(demo.Layer)->CrownShade >= 0.3f);
	}
}
