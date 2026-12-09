// The two content diagnostics, `MeshGrid.luau` and `Assets.luau`: each stands
// on a terrace under a neutral daylight sky, with its demo camera framing what
// it places, and keeps the fallbacks that make a content failure obvious.

#include <engine/core/Name.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <string>

TEST_SUITE_ID("engine.examples.e2e.contentdemos")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scripthost.scripting")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;

namespace {
	constexpr float TICK = 1.0f / 60.0f;

	struct StagedAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		StagedAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}

		~StagedAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	// A scene loaded as a host that also views it, so its camera companion runs.
	struct Loaded {
		StagedAssets Assets;
		Store World;
		engine::ecs::Scheduler Systems;

		explicit Loaded(const char *scene) : World(scene) {
			engine::script::RuntimeLimits limits;
			limits.Role = engine::script::HostRole::OfBoth();
			std::string error;
			const bool loaded = engine::examples::LoadScene(
				World, Systems, engine::examples::ExamplePath(scene), error, nullptr, &limits
			);
			INFO(error);
			REQUIRE(loaded);
		}

		const engine::scene::Transform &At(const char *name) {
			const Entity part = World.FindFirstChild(engine::scene::WorkspaceOf(World), name);
			INFO(name);
			REQUIRE(part != NULL_ENTITY);
			const auto *at = World.Get<engine::scene::Transform>(part);
			REQUIRE(at != nullptr);
			return *at;
		}

		// The cosine between the active camera's look and the line to `name`.
		float Facing(const char *expectedCamera, const char *name) {
			const auto *active = World.Resource<engine::scene::ActiveCamera>();
			REQUIRE(active != nullptr);
			CHECK(World.InstanceNameOf(active->Entity) == Name(expectedCamera));
			const auto *eye = World.Get<engine::scene::Transform>(active->Entity);
			REQUIRE(eye != nullptr);
			return (At(name).Frame.Position - eye->Frame.Position).Unit().Dot(eye->Frame.LookVector());
		}

		// Daylight from the built-in sky, air and clouds, and the terrace and
		// lawn under the scene's own floor.
		void CheckDaylight(const char *floor) {
			const engine::scene::WorldLighting lighting = engine::scene::LightingOf(World);
			CHECK(lighting.EnvironmentState.Skybox == engine::scene::SkyboxSource::Compute);
			CHECK(
				lighting.EnvironmentState.SkyCompute.Shader == engine::scene::SkyboxComputeShader::Gradient
			);
			CHECK(lighting.EnvironmentState.HasAtmosphereCompute);
			CHECK(lighting.EnvironmentState.HasClouds);
			const float floorY = At(floor).Frame.Position.Y;
			CHECK(At("Terrace").Frame.Position.Y < floorY);
			CHECK(At("Lawn").Frame.Position.Y < At("Terrace").Frame.Position.Y);
		}
	};
}

TEST_CASE("the mesh grid stands on a lit terrace and frames its cells", "[examples][scene][content]") {
	Loaded scene("MeshGrid.luau");
	scene.CheckDaylight("Baseplate");

	// The built-ins land on the first beats with no store; the missing sheet
	// part and the back mirror are there from the start.
	for (int tick = 0; tick < 5; tick++)
		scene.Systems.Tick(scene.World, TICK);
	for (const char *builtin : {"engine.Cube", "engine.Sphere", "engine.Cylinder", "engine.Plane"}) {
		INFO(builtin);
		CHECK(scene.Facing("Eye", builtin) > 0.8f);
	}
	CHECK(scene.Facing("Eye", "MissingTexture") > 0.9f);
	(void)scene.At("BackMirror");
}

TEST_CASE("the asset bays stand on a lit terrace in one framed row", "[examples][scene][content]") {
	Loaded scene("Assets.luau");
	scene.CheckDaylight("Floor");

	// Every bay, outer two included, is inside the frame.
	for (const char *pedestal :
		 {"MeshPartPedestal",
		  "TexturePedestal",
		  "GIFPedestal",
		  "ImagePedestal",
		  "AudioPedestal",
		  "VideoPedestal"}) {
		INFO(pedestal);
		CHECK(scene.Facing("AssetsCamera", pedestal) > 0.75f);
	}
	(void)scene.At("MeshShowpiece");
	(void)scene.At("VideoPane");
}
