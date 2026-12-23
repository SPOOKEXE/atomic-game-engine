// The courtyard that shows the engine's frames one after another: it asks for one
// of them by name, and its key steps through every one the engine has for it.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/DemosLoader.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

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

	// E goes on from the one on show, and round past the last.
	store.SetResource(engine::scene::InputState{});
	const auto press = [&](bool shift) {
		using engine::scene::KeyCode;
		for (const bool down : {true, false}) {
			auto *input = store.ResourceMutable<engine::scene::InputState>();
			input->Previous = input->Down;
			input->Down.Set(KeyCode::LeftShift, shift);
			input->Down.Set(KeyCode::E, down);
			systems.Tick(store, 1.0f / 60.0f);
		}
		return engine::scene::RenderingProfileOf(store);
	};
	CHECK(press(false) == Name("Path Traced"));
	std::vector<Name> stepped;
	do {
		stepped.push_back(press(false));
		INFO(stepped.back().Text());
		REQUIRE(engine::graph::BuiltinFrame(stepped.back()) != nullptr);
	} while (stepped.back() != Name("Path Traced") && stepped.size() < 16);
	// The cheapest first. The rest of the default ones are for other cameras.
	CHECK(stepped.front() == Name("Default PBR"));
	for (const Name frame : engine::graph::BuiltinFrames()) {
		INFO(frame.Text());
		const bool shown = std::ranges::find(stepped, frame) != stepped.end();
		CHECK(shown == (frame == Name("Default PBR") || !frame.Text().starts_with("Default")));
	}
	CHECK(press(true) == Name("Ray Traced Quality"));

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
