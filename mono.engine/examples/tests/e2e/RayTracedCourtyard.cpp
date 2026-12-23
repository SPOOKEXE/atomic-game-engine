// The courtyard that shows the engine's frames one after another: it asks for one
// of them by name, and every name its key steps through is one the engine has.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/DemosLoader.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

TEST_SUITE_ID("engine.examples.e2e.raytracedcourtyard")
TEST_TIER("e2e")
TEST_DEPENDS("engine.graph.pipelinedocument")
TEST_DEPENDS("engine.scripthost.scripting")

namespace {
	using engine::core::Name;
	using engine::ecs::Entity;
	using engine::ecs::Store;

	struct CourtyardAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();
		CourtyardAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}
		~CourtyardAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};
}

TEST_CASE("the courtyard steps through frames the engine has", "[examples][scene][raytrace]") {
	const CourtyardAssets assets;
	Store store("ray_traced_courtyard");
	engine::ecs::Scheduler systems;
	engine::script::RuntimeLimits limits;
	limits.Role = engine::script::HostRole::OfBoth();
	std::string error;
	const bool loaded = engine::examples::LoadScene(
		store, systems, engine::examples::ExamplePath("RayTracedCourtyard.luau"), error, nullptr, &limits
	);
	INFO(error);
	REQUIRE(loaded);

	const Name chosen = engine::scene::RenderingProfileOf(store);
	CHECK(chosen == Name("Ray Traced Quality"));
	CHECK(engine::graph::BuiltinFrame(chosen) != nullptr);

	// The list in the client's script, in its own words.
	std::ifstream input(
		engine::core::Paths::Assets() / "examples" / "scripts" / "client" / "DemoCameras" /
			"RayTracedCourtyard.client.luau",
		std::ios::binary
	);
	REQUIRE(input);
	const std::string script(std::istreambuf_iterator<char>(input), {});
	CHECK(script.find("\"Default PBR\"") != std::string::npos);
	for (const Name frame : engine::graph::BuiltinFrames()) {
		// The rest of the default ones are for other cameras.
		if (frame.Text().starts_with("Default")) continue;
		INFO(frame.Text());
		CHECK(script.find("\"" + std::string(frame.Text()) + "\"") != std::string::npos);
	}

	// What turns moves by itself, so the picture has a moving shadow to follow.
	const Entity arm = store.FindFirstChild(engine::scene::WorkspaceOf(store), "ArmLong");
	REQUIRE(arm != engine::ecs::NULL_ENTITY);
	const auto *at = store.Get<engine::scene::Transform>(arm);
	REQUIRE(at != nullptr);
	const engine::core::Vector3 before = at->Frame.LookVector();
	for (int tick = 0; tick < 30; ++tick)
		systems.Tick(store, 1.0f / 60.0f);
	CHECK((store.Get<engine::scene::Transform>(arm)->Frame.LookVector() - before).Magnitude() > 0.1f);
}
