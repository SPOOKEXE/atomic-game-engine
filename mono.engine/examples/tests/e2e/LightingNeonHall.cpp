// The neon hall of the lighting suite, which is drawn with rays by the settings it gives
// Lighting, and what its panel's settings do to them while it runs.

#include "LightingSuite.hpp"

#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/environment/RaytraceOptions.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <utility>

TEST_SUITE_ID("engine.examples.e2e.lighting-neonhall")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scene.raytrace-options")
TEST_DEPENDS("engine.scripthost.scripting")

TEST_CASE(
	"the neon hall is lit by its ray tracing settings, and the panel changes them",
	"[examples][scene][raytrace]"
) {
	using engine::core::Name;
	using engine::ecs::Entity;
	using namespace engine::scene;
	engine::examples::testing::LightingSuite suite;
	const bool loaded = suite.Load("Scene=NeonHall,Panel=false");
	INFO(suite.Error);
	REQUIRE(loaded);

	RaytraceOptions quality;
	quality.Enabled = true;
	CHECK(RaytraceOptionsOf(suite.World) == quality);
	CHECK(quality.Upscaler == RaytraceUpscaler::None);

	// As the panel asks for it, from a player's script to the server's.
	const auto set = [&](const std::string &key, const std::string &value) {
		REQUIRE(suite.Runtime->Run(
			"game:GetService(\"ReplicatedStorage\").LightingControl:FireServer(\"Set\", \"" + key + "\", " +
				value + ")",
			"panel"
		));
		suite.Tick(4);
		return RaytraceOptionsOf(suite.World);
	};
	const auto fast = set("Mode", "\"Performance\"");
	REQUIRE(fast);
	CHECK(fast->Reflections == RaytraceResolution::Half);
	CHECK(fast->Bounces == 2);
	const auto clouded = set("RaytraceRefraction", "\"Off\"");
	REQUIRE(clouded);
	CHECK(clouded->Refraction == RaytraceResolution::Off);
	const auto balanced = set("Mode", "\"Balanced\"");
	REQUIRE(balanced);
	CHECK(balanced->Reflections == RaytraceResolution::Full);
	const auto paths = set("Mode", "\"PathTraced\"");
	REQUIRE(paths);
	CHECK(paths->Mode == RaytraceMode::PathTraced);
	CHECK(paths->Bounces == quality.Bounces);
	CHECK_FALSE(set("Mode", "\"Raster\""));
	CHECK(set("Mode", "\"Quality\"") == quality);
	for (const auto &[name, upscaler] :
		 {std::pair{"FSR2", RaytraceUpscaler::FSR2},
		  std::pair{"Temporal", RaytraceUpscaler::Temporal},
		  std::pair{"FSR1", RaytraceUpscaler::FSR1},
		  std::pair{"None", RaytraceUpscaler::None}}) {
		const auto upscaled = set("RaytraceUpscaler", "\"" + std::string(name) + "\"");
		REQUIRE(upscaled);
		CHECK(upscaled->Upscaler == upscaler);
	}

	// They are Lighting's own, with no instance made for them.
	CHECK(suite.World.CountMatching<RaytraceOptions>() == 1);
	CHECK(suite.World.Has<RaytraceOptions>(suite.Lighting()));

	// What shows whether glass bends: solid glass that turns.
	const Entity cube = suite.World.FindFirstChild(suite.Scene("NeonHall"), "GlassCube1", true);
	REQUIRE(cube != engine::ecs::NULL_ENTITY);
	const engine::core::Vector3 before = suite.World.Get<Transform>(cube)->Frame.LookVector();
	suite.Tick(30);
	CHECK((suite.World.Get<Transform>(cube)->Frame.LookVector() - before).Magnitude() > 0.05f);
}
