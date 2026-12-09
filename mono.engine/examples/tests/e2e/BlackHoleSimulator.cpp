// The black-hole camera keeps its nearby visual field inside its frustum, and
// the scene composes its lens and its glow from two independent instances.

#include <engine/core/Paths.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/content/ShaderLens.hpp>
#include <engine/scene/environment/LightEmitter.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <filesystem>
#include <string>

TEST_SUITE_ID("engine.examples.e2e.blackholesimulator")
TEST_TIER("e2e")
TEST_DEPENDS("engine.graph.frustum")
TEST_DEPENDS("engine.scripthost.scripting")

namespace {

	struct StagedAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		StagedAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}

		~StagedAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	// Loads the demo scene into a fresh world.
	void LoadBlackHole(engine::ecs::Store &store, engine::ecs::Scheduler &systems) {
		engine::script::RuntimeLimits limits;
		limits.Role = engine::script::HostRole::OfBoth();
		std::string error;
		INFO(error);
		REQUIRE(
			engine::examples::LoadScene(
				store,
				systems,
				engine::examples::ExamplePath("BlackHoleSimulator.luau"),
				error,
				nullptr,
				&limits
			)
		);
	}
}

TEST_CASE("the black-hole camera keeps close visual detail beyond its near plane", "[examples][black-hole]") {
	const StagedAssets assets;
	engine::ecs::Store store("black-hole");
	engine::ecs::Scheduler systems;
	LoadBlackHole(store, systems);

	const auto *active = store.Resource<engine::scene::ActiveCamera>();
	REQUIRE(active != nullptr);
	const auto *camera = store.Get<engine::scene::Camera>(active->Entity);
	REQUIRE(camera != nullptr);

	// The eye is five centimetres above the horizon. A local particle at three
	// centimetres must remain in the culling volume; the former default clipped it.
	const engine::core::CFrame eye =
		engine::core::CFrame::LookAt(engine::core::Vector3{0.0f, 0.0f, 5.55f}, engine::core::Vector3::Zero);
	const engine::core::AABB nearby = engine::core::AABB::FromCentre(
		engine::core::Vector3{0.0f, 0.0f, 5.52f}, engine::core::Vector3{0.005f, 0.005f, 0.005f}
	);
	const engine::graph::Frustum closeFrustum = engine::graph::Frustum::FromViewProjection(
		engine::scene::ResolveCamera(eye, *camera, 16.0f / 9.0f).ViewProjection
	);
	CHECK(closeFrustum.Intersects(nearby));

	engine::scene::Camera defaultCamera = *camera;
	defaultCamera.NearPlane = 0.1f;
	const engine::graph::Frustum defaultFrustum = engine::graph::Frustum::FromViewProjection(
		engine::scene::ResolveCamera(eye, defaultCamera, 16.0f / 9.0f).ViewProjection
	);
	CHECK_FALSE(defaultFrustum.Intersects(nearby));
}

TEST_CASE("the black hole draws its glow after the lens, from a separate emitter", "[examples][black-hole]") {
	const StagedAssets assets;
	engine::ecs::Store store("black-hole-glow");
	engine::ecs::Scheduler systems;
	LoadBlackHole(store, systems);

	std::array<engine::scene::ShaderLensState, engine::scene::MAX_SCENE_SHADER_LENSES> resolved;
	REQUIRE(engine::scene::ResolveShaderLenses(store, resolved) == 2);

	const engine::scene::ShaderLensState &lens = resolved[0];
	CHECK(lens.Shader == engine::core::Name("gravitational-lens"));
	CHECK(lens.InnerRadius == 5.5f);

	// The photon ring hugs the horizon sphere it is parented to and reaches
	// the lens edge, tinted orange.
	const engine::scene::ShaderLensState &glow = resolved[1];
	CHECK(glow.Shader == engine::scene::LightFieldShader());
	CHECK(glow.Frame.Position == lens.Frame.Position);
	CHECK(glow.InnerRadius == 5.5f);
	CHECK(glow.Radius == lens.Radius);
	CHECK(glow.Strength > 0.0f);
	CHECK(glow.Colour.R > glow.Colour.G);
	CHECK(glow.Colour.G > glow.Colour.B);
}
