// The light scattering demo without a picture: its sand, samples and clouds all scatter, its
// shore and slabs can be wet, and every material it wears came with the program.

#include "../ShippedMaterials.hpp"

#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/scene/Volume.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/environment/LightingEffects.hpp>
#include <engine/scene/environment/SurfaceWetness.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <span>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.examples.e2e.lightscattering")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scene.volume")

TEST_CASE("the light scattering demo scatters in every medium it shows", "[examples][scene]") {
	namespace scene = engine::scene;
	const std::filesystem::path before = engine::core::Paths::Assets();
	engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
	engine::ecs::Store world("LightScattering.luau");
	engine::ecs::Scheduler systems;
	engine::script::RuntimeLimits limits;
	limits.Role = engine::script::HostRole::OfBoth();
	std::string error;
	std::shared_ptr<engine::script::Runtime> running;
	const bool loaded = engine::examples::LoadScene(
		world, systems, engine::examples::ExamplePath("LightScattering.luau"), error, &running, &limits
	);
	engine::core::Paths::SetAssetsOverride(before);
	INFO(error);
	REQUIRE(loaded);

	size_t clouds = 0, bleeding = 0, sparkling = 0;
	world.Each<const scene::CloudCompute>([&](engine::ecs::Entity, const scene::CloudCompute &cloud) {
		clouds += cloud.Scattering > 0.0f ? 1 : 0;
	});
	world.Each<const scene::MaterialRef>([&](engine::ecs::Entity, const scene::MaterialRef &material) {
		bleeding += material.Scattering > 0.0f ? 1 : 0;
		sparkling += material.Sparkle > 0.0f ? 1 : 0;
	});
	CHECK(clouds == 1);
	CHECK(bleeding == 3);
	CHECK(sparkling == 1);
	size_t auroras = 0;
	world.Each<const scene::AuroraEffect>([&](engine::ecs::Entity, const scene::AuroraEffect &aurora) {
		// It waits for the night.
		auroras += aurora.Enabled ? 0 : 1;
	});
	CHECK(auroras == 1);
	std::array<scene::VolumeState, 8> puffs;
	REQUIRE(scene::ResolveVolumes(world, puffs) == 6);
	for (size_t index = 0; index < 6; ++index)
		CHECK(puffs[index].Scattering == 1.0f);

	// One slab under water and two under one oil, which ages.
	size_t water = 0, oil = 0, shores = 0;
	world.Each<const scene::SurfaceWetness>([&](engine::ecs::Entity, const scene::SurfaceWetness &fluid) {
		if (fluid.AgeTime == 0.0f)
			water++;
		else
			oil += fluid.AgedGloss < fluid.Gloss && fluid.AgedColor.R < fluid.Color.R ? 1 : 0;
	});
	CHECK(water == 1);
	CHECK(oil == 2);
	world.Each<const scene::WaterBody, const scene::WaterAppearance>(
		[&](engine::ecs::Entity, const scene::WaterBody &body, const scene::WaterAppearance &look) {
			shores += body.ShoreWaves && look.ShoreShine > 0.0f && look.Caustics > 0.0f ? 1 : 0;
		}
	);
	CHECK(shores == 1);

	// The tank: six panes of glass round a box of water. And two mouths that lead to each other.
	size_t panes = 0, boxes = 0, mouths = 0;
	world.Each<const scene::MaterialRef>([&](engine::ecs::Entity, const scene::MaterialRef &material) {
		panes += material.TransmissionFactor == 1.0f && material.RoughnessMap.IsValid() ? 1 : 0;
	});
	world.Each<const scene::WaterBody>([&](engine::ecs::Entity, const scene::WaterBody &body) {
		boxes += body.Shape == scene::WaterShape::Box ? 1 : 0;
	});
	world.Each<const scene::Wormhole>([&](engine::ecs::Entity, const scene::Wormhole &) { ++mouths; });
	CHECK(panes == 6);
	CHECK(boxes == 1);
	CHECK(mouths == 2);

	const auto named = engine::examples::test::MaterialsOf(world);
	REQUIRE(named.contains("demoassets/LightScattering/image/glitter.amat"));
	REQUIRE(named.contains("demoassets/LightScattering/image/gold.amat"));
	REQUIRE(named.contains("demoassets/shared/image/ground/sand.amat"));
	const std::filesystem::path assets = engine::core::Paths::Base().parent_path() / "assets";
	// What L puts in place of the net of light on the bed.
	CHECK(std::filesystem::is_regular_file(assets / "demoassets/LightScattering/image/wave_light.atex"));
	const auto read = [&assets](const std::string &name) {
		INFO(name);
		std::ifstream file(assets / name, std::ios::binary);
		const std::vector<char> text{std::istreambuf_iterator<char>(file), {}};
		const auto bytes = std::as_bytes(std::span(text));
		engine::core::ByteReader reader(bytes);
		engine::assets::MaterialData material;
		REQUIRE(engine::assets::Material::Read(reader, material));
		CHECK(std::filesystem::is_regular_file(assets / material.ColourMap));
		return material;
	};
	for (const std::string &name : named) {
		INFO(name);
		const engine::assets::MaterialData material = read(name);
		// All but the stone of the slabs.
		CHECK((material.Sparkle > 0.0f) != (name == "demoassets/shared/image/ground/cliff.amat"));
		if (!material.ScatterMap.empty())
			CHECK(std::filesystem::is_regular_file(assets / material.ScatterMap));
	}
	// The gold is the one with a map of every kind.
	const engine::assets::MaterialData gold = read("demoassets/LightScattering/image/gold.amat");
	for (const auto &map : {gold.NormalMap, gold.PackedPbrMap, gold.ScatterMap}) {
		REQUIRE_FALSE(map.empty());
		CHECK(std::filesystem::is_regular_file(assets / map));
	}
	// What X puts in their place: the same pictures, and nothing scatters.
	for (const char *name :
		 {"demoassets/shared/image/ground/sand_dull.amat",
		  "demoassets/LightScattering/image/gold_dull.amat",
		  "demoassets/LightScattering/image/snow_dull.amat",
		  "demoassets/LightScattering/image/glitter_dull.amat"}) {
		INFO(name);
		const engine::assets::MaterialData material = read(name);
		CHECK(material.Sparkle == 0.0f);
		CHECK(material.Scattering == 0.0f);
	}
}
