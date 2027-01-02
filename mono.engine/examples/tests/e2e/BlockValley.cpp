// The valley of blocks: which blocks wear a pack's material and which a shader of
// the scene, that hidden faces are left out, and that a look changes the light
// and the pass over the scene.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <set>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.examples.blockvalley")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scripthost.scripting")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Scheduler;
using engine::ecs::Store;

TEST_CASE("the block valley wears its packs and its looks", "[examples][scene][materials][packs]") {
	const std::filesystem::path previous = engine::core::Paths::Assets();
	engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
	Store store{"valley"};
	Scheduler systems;
	std::string error;
	engine::script::RuntimeLimits limits;
	limits.Role = engine::script::HostRole::OfBoth();
	const bool loaded = engine::examples::LoadScene(
		store, systems, engine::examples::ExamplePath("BlockValley.luau"), error, nullptr, &limits
	);
	engine::core::Paths::SetAssetsOverride(previous);
	INFO(error);
	REQUIRE(loaded);
	const auto tick = [&](int count) {
		for (int index = 0; index < count; ++index)
			systems.Tick(store, 1.0f / 60.0f);
	};
	// Each mesh waits for the editable mesh barrier of one tick.
	tick(200);

	const Entity workspace = engine::scene::WorkspaceOf(store);
	std::set<std::string> packs, shaders;
	size_t meshes = 0, triangles = 0, boxes = 0;
	store.EachChild(workspace, [&](Entity child) {
		boxes += store.InstanceNameOf(child) == Name("Ground") ? 1 : 0;
		if (const auto *mesh = store.Get<engine::scene::EditableMesh>(child)) {
			++meshes;
			triangles += mesh->Indices.size() / 3;
		}
		store.EachChild(child, [&](Entity under) {
			const auto *material = store.Get<engine::scene::MaterialRef>(under);
			if (material == nullptr) return;
			if (material->Shader.IsValid()) shaders.insert(std::string(material->Shader.Text()));
			if (material->Asset.IsValid()) packs.insert(std::string(material->Asset.Text()));
		});
	});
	CHECK(
		shaders == std::set<std::string>{
					   "BlockGrass", "BlockLamp", "BlockLeaves", "BlockPlant", "BlockRock", "BlockSand"
				   }
	);
	CHECK(packs.contains("packs/mosque/stone_repeat.amat"));
	CHECK(packs.contains("packs/mosque/prismarine_bricks_repeat.amat"));
	CHECK(packs.contains("packs/chronos/copper_block_repeat.amat"));
	CHECK(packs.contains("packs/mattest/gold_block_10.amat"));
	CHECK(packs.contains("packs/mattest/iron_block_0.amat"));
	CAPTURE(meshes, triangles, boxes, packs.size());
	// One mesh a material and two of leaves: far fewer than there are blocks.
	CHECK(meshes == packs.size() + shaders.size() + 1);
	// About 46 by 38 columns up to 20 blocks tall: whole cubes would take ten times this.
	CHECK(triangles > 10'000);
	CHECK(triangles < 60'000);
	CHECK(boxes < 2'500);

	const auto look = [&](const char *name) {
		engine::ecs::AttributeValue value;
		value.Type = engine::ecs::PropertyType::String;
		value.String = name;
		REQUIRE(engine::ecs::SetAttribute(store, workspace, Name("Look"), value));
		tick(2);
		return engine::scene::LightingOf(store);
	};
	const auto golden = look("Golden");
	// One wind: the clouds', which the plants, the leaves and the pond take their half of.
	const engine::scene::Environment sky = engine::scene::EnvironmentOf(store);
	CHECK(sky.HasClouds);
	CHECK(engine::scene::BreezeOf(sky.CloudLayer).X > 3.0f);
	// A post-process shader of its own would draw in place of the tone map, and lose the bloom.
	CHECK_FALSE(engine::scene::PostProcessShaderOf(store).IsValid());
	CHECK(golden.BloomIntensity > 0.0f);
	// The camera script's shafts, which know the way to the sun, then the light that adds them.
	REQUIRE(golden.PassCount == 2);
	CHECK(golden.Passes[0].Shader == Name("BlockShafts"));
	CHECK_FALSE(golden.Passes[0].Composite);
	const auto &sun = golden.Passes[0].Parameters;
	CHECK(sun[0] * sun[0] + sun[1] * sun[1] + sun[2] * sun[2] == Catch::Approx(1.0f).margin(0.001));
	CHECK(golden.Passes[1].Shader == Name("BlockLight"));
	const auto misty = look("Misty");
	REQUIRE(misty.PassCount == 2);
	// Ahead of the first view in the mist, behind it in the evening.
	CHECK(misty.Passes[0].Parameters[2] < 0.0f);
	CHECK(golden.Passes[0].Parameters[2] > 0.0f);
	const auto day = look("Day");
	CHECK(day.BloomIntensity < golden.BloomIntensity);
	REQUIRE(day.PassCount == 1);
	CHECK(day.Passes[0].Parameters != golden.Passes[1].Parameters);
	CHECK_FALSE(day.Direction == golden.Direction);
	const auto night = look("Night");
	CHECK(night.BloomIntensity > golden.BloomIntensity);
	REQUIRE(night.PassCount == 1);
	CHECK(night.Passes[0].Parameters != golden.Passes[1].Parameters);
}
