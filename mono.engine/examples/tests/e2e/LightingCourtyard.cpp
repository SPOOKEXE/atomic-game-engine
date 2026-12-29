// The courtyard of the lighting suite: it comes up in one of the engine's own frames, and a
// moving shadow in it shows how each of them follows.

#include "LightingSuite.hpp"

#include <engine/graph/PipelineDocument.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.examples.e2e.lighting-courtyard")
TEST_TIER("e2e")
TEST_DEPENDS("engine.graph.pipelinedocument")
TEST_DEPENDS("engine.scripthost.scripting")

TEST_CASE(
	"the courtyard is drawn by a frame the engine has and never stands still", "[examples][scene][raytrace]"
) {
	using engine::core::Name;
	engine::examples::testing::LightingSuite suite;
	const bool loaded = suite.Load("Scene=Courtyard,Panel=false");
	INFO(suite.Error);
	REQUIRE(loaded);

	const Name chosen = engine::scene::RenderingProfileOf(suite.World);
	CHECK(chosen == Name("Ray Traced Quality"));
	CHECK(engine::graph::BuiltinFrame(chosen) != nullptr);

	const engine::ecs::Entity arm = suite.World.FindFirstChild(suite.Scene("Courtyard"), "ArmLong");
	REQUIRE(arm != engine::ecs::NULL_ENTITY);
	const auto *at = suite.World.Get<engine::scene::Transform>(arm);
	REQUIRE(at != nullptr);
	const engine::core::Vector3 before = at->Frame.LookVector();
	suite.Tick(30);
	const engine::core::Vector3 after = suite.World.Get<engine::scene::Transform>(arm)->Frame.LookVector();
	CHECK((after - before).Magnitude() > 0.1f);
}
