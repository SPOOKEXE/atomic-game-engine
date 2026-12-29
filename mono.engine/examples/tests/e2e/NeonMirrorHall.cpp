// The neon hall, which is drawn with rays by the settings it gives Lighting, and whose keys
// change them while it runs.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/DemosLoader.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/environment/RaytraceOptions.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <string>

TEST_SUITE_ID("engine.examples.e2e.neonmirrorhall")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scene.raytrace-options")
TEST_DEPENDS("engine.scripthost.scripting")

namespace {
	using engine::core::Name;
	using engine::ecs::Entity;
	using engine::ecs::Store;
	using namespace engine::scene;

	struct HallAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();
		HallAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}
		~HallAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};
}

TEST_CASE(
	"the neon hall is lit by its ray tracing settings, and its keys change them",
	"[examples][scene][raytrace]"
) {
	const HallAssets assets;
	Store store("neon_mirror_hall");
	engine::ecs::Scheduler systems;
	engine::script::RuntimeLimits limits;
	limits.Role = engine::script::HostRole::OfBoth();
	std::string error;
	const bool loaded = engine::examples::LoadScene(
		store, systems, engine::examples::ExamplePath("NeonMirrorHall.luau"), error, nullptr, &limits
	);
	INFO(error);
	REQUIRE(loaded);

	RaytraceOptions quality;
	quality.Enabled = true;
	CHECK(RaytraceOptionsOf(store) == quality);
	CHECK(quality.Upscaler == RaytraceUpscaler::None);

	store.SetResource(InputState{});
	const auto press = [&](KeyCode key) {
		for (const bool down : {true, false}) {
			auto *input = store.ResourceMutable<InputState>();
			input->Previous = input->Down;
			input->Down.Set(key, down);
			systems.Tick(store, 1.0f / 60.0f);
		}
		// The key goes to the scene's script and back.
		for (int tick = 0; tick < 3; ++tick)
			systems.Tick(store, 1.0f / 60.0f);
		return RaytraceOptionsOf(store);
	};
	const auto fast = press(KeyCode::T);
	REQUIRE(fast);
	CHECK(fast->Reflections == RaytraceResolution::Half);
	CHECK(fast->Bounces == 2);
	const auto clouded = press(KeyCode::G);
	REQUIRE(clouded);
	CHECK(clouded->Refraction == RaytraceResolution::Off);
	// Glass stays as it was set through every profile.
	const auto balanced = press(KeyCode::T);
	REQUIRE(balanced);
	CHECK(balanced->Reflections == RaytraceResolution::Full);
	CHECK(balanced->Refraction == RaytraceResolution::Off);
	const auto paths = press(KeyCode::T);
	REQUIRE(paths);
	CHECK(paths->Mode == RaytraceMode::PathTraced);
	CHECK(paths->Refraction == RaytraceResolution::Off);
	CHECK(paths->Bounces == quality.Bounces);
	CHECK_FALSE(press(KeyCode::R));
	REQUIRE(press(KeyCode::R));
	REQUIRE(press(KeyCode::G));
	CHECK(press(KeyCode::T) == quality);
	for (const RaytraceUpscaler next :
		 {RaytraceUpscaler::FSR2,
		  RaytraceUpscaler::Temporal,
		  RaytraceUpscaler::FSR1,
		  RaytraceUpscaler::None}) {
		const auto upscaled = press(KeyCode::U);
		REQUIRE(upscaled);
		CHECK(upscaled->Upscaler == next);
	}

	// They are Lighting's own, with no instance made for them.
	CHECK(store.CountMatching<RaytraceOptions>() == 1);
	CHECK(store.Has<RaytraceOptions>(ServiceOf(store, engine::ecs::Classes::Find(Name("Lighting")))));

	// What shows whether glass bends: solid glass that turns.
	const Entity hall = store.FindFirstChild(WorkspaceOf(store), "NeonMirrorHall");
	REQUIRE(hall != engine::ecs::NULL_ENTITY);
	const Entity cube = store.FindFirstChild(hall, "GlassCube1");
	REQUIRE(cube != engine::ecs::NULL_ENTITY);
	const engine::core::Vector3 before = store.Get<Transform>(cube)->Frame.LookVector();
	for (int tick = 0; tick < 30; ++tick)
		systems.Tick(store, 1.0f / 60.0f);
	CHECK((store.Get<Transform>(cube)->Frame.LookVector() - before).Magnitude() > 0.05f);
}
