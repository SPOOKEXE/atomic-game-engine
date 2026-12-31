// The Fur demo without a picture: every coat it promises is worn by a part, and the styles of
// its strands are ones the engine reads.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/materials/Fur.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/StrandStyle.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <memory>
#include <string>

TEST_SUITE_ID("engine.examples.e2e.fur")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scene.strandstyle")

TEST_CASE("the fur demo dresses all its things in coats the engine reads", "[examples][scene]") {
	namespace scene = engine::scene;
	const std::filesystem::path before = engine::core::Paths::Assets();
	engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
	engine::ecs::Store world("Fur.luau");
	engine::ecs::Scheduler systems;
	engine::script::RuntimeLimits limits;
	limits.Role = engine::script::HostRole::OfBoth();
	std::string error;
	std::shared_ptr<engine::script::Runtime> running;
	const bool loaded = engine::examples::LoadScene(
		world, systems, engine::examples::ExamplePath("Fur.luau"), error, &running, &limits
	);
	engine::core::Paths::SetAssetsOverride(before);
	INFO(error);
	REQUIRE(loaded);
	const engine::ecs::Entity workspace = scene::WorkspaceOf(world);
	const auto standing = [&](const char *name) {
		return world.FindFirstChild(workspace, name) != engine::ecs::NULL_ENTITY;
	};
	// Meshes are made while the script sleeps, and `Clipped` is the last thing it places.
	for (int tick = 0; tick < 1200 && !standing("Clipped"); ++tick)
		systems.Tick(world, 1.0f / 60.0f);
	INFO(running->LastError());
	REQUIRE(running->LastError().empty());

	size_t styles = 0;
	for (const char *const name :
		 {"Leopard",
		  "Spikes",
		  "Wool",
		  "Scarf",
		  "Fox",
		  "Head",
		  "Hair",
		  "MoustacheLeft",
		  "MoustacheRight",
		  "Hedge",
		  "Clipped"}) {
		INFO(name);
		const engine::ecs::Entity part = world.FindFirstChild(workspace, name);
		REQUIRE(part != engine::ecs::NULL_ENTITY);
		const engine::ecs::Entity material = scene::MaterialOf(world, part);
		REQUIRE(material != engine::ecs::NULL_ENTITY);
		const auto &row = *world.Get<scene::MaterialRef>(material);
		CHECK((row.Shader.Text() == "engine.Fur" || row.Shader.Text() == "engine.Hedge"));
		if (!row.MaterialTexture1.IsValid()) continue;
		scene::StrandStyle style;
		std::string problem;
		CHECK(scene::ParseStrandStyle(row.MaterialTexture1.Text(), style, &problem));
		INFO(problem);
		++styles;
	}
	CHECK(styles == 5);

	// The rabbit is a model: its skin lies in hair the way a picture says, and both pictures are the demo's
	// own.
	const engine::ecs::Entity rabbit = world.FindFirstChild(workspace, "Rabbit");
	REQUIRE(rabbit != engine::ecs::NULL_ENTITY);
	for (const char *const name : {"RabbitWhiskers", "RabbitEye-1", "RabbitEye1", "RabbitPaper"}) {
		INFO(name);
		CHECK(world.FindFirstChild(rabbit, name) != engine::ecs::NULL_ENTITY);
	}
	const engine::ecs::Entity skin = world.FindFirstChild(rabbit, "RabbitSkin");
	REQUIRE(skin != engine::ecs::NULL_ENTITY);
	// The model holds the coat, and only the skin has no Material of its own.
	const engine::ecs::Entity fur = scene::MaterialOf(world, skin);
	CHECK(world.IsA(fur, scene::FurClass()));
	CHECK(world.ParentOf(fur) == rabbit);
	CHECK(scene::MaterialOf(world, world.FindFirstChild(rabbit, "RabbitEye1")) != fur);
	const auto &coat = *world.Get<scene::MaterialRef>(fur);
	CHECK(coat.Shader.Text() == "engine.Fur");
	CHECK(coat.MaterialTexture0.Text().ends_with("image/rabbit-coat.atex"));
	scene::StrandStyle sleek;
	REQUIRE(scene::ParseStrandStyle(coat.MaterialTexture1.Text(), sleek, nullptr));
	CHECK(sleek.Lying == 1.0f);
	CHECK(sleek.Fins > 0.0f);
}
