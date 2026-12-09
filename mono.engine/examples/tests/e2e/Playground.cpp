// The playground: a morning meadow a character spawns into, with a spiral of
// slabs, stepping stones and a balance beam to climb, and a framed demo camera
// that hands itself to the character once one exists.

#include <engine/core/Name.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <string>

TEST_SUITE_ID("engine.examples.e2e.playground")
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

	// Where a part named under Workspace stands.
	engine::core::Vector3 PositionOf(Store &store, const std::string &name) {
		const Entity part = store.FindFirstChild(engine::scene::WorkspaceOf(store), name);
		REQUIRE(part != NULL_ENTITY);
		const auto *at = store.Get<engine::scene::Transform>(part);
		REQUIRE(at != nullptr);
		return at->Frame.Position;
	}
}

TEST_CASE("the playground is a lit meadow with a climbable course", "[examples][scene][playground]") {
	const StagedAssets assets;
	Store store("examples.playground");
	engine::ecs::Scheduler systems;
	engine::script::RuntimeLimits limits;
	limits.Role = engine::script::HostRole::OfBoth();
	std::string error;
	const bool loaded = engine::examples::LoadScene(
		store, systems, engine::examples::ExamplePath("Playground.luau"), error, nullptr, &limits
	);
	INFO(error);
	REQUIRE(loaded);

	// Morning sky, air, clouds and haze.
	const engine::scene::WorldLighting lighting = engine::scene::LightingOf(store);
	CHECK(lighting.EnvironmentState.Skybox == engine::scene::SkyboxSource::Compute);
	CHECK(lighting.EnvironmentState.SkyCompute.Shader == engine::scene::SkyboxComputeShader::Gradient);
	CHECK(lighting.EnvironmentState.HasAtmosphereCompute);
	CHECK(lighting.EnvironmentState.AirCompute.Shader == engine::scene::AtmosphereProceduralShader::Earth);
	CHECK(lighting.EnvironmentState.HasClouds);
	CHECK(lighting.FogStart == Catch::Approx(160.0f));

	// The spawn is where `FindSpawn` looks, and the spiral climbs `TowerA` two
	// studs a slab, one jump each, from the ground to just under its top.
	const engine::core::Vector3 spawn = PositionOf(store, "SpawnLocation");
	const engine::core::Vector3 tower = PositionOf(store, "TowerA");
	float previousTop = 0.0f;
	for (int index = 1; index <= 11; index++) {
		INFO("slab " << index);
		const engine::core::Vector3 slab = PositionOf(store, "SpiralSlab" + std::to_string(index));
		const float top = slab.Y + 0.5f;
		CHECK(top - previousTop == Catch::Approx(2.0f));
		previousTop = top;
		const float dx = slab.X - tower.X;
		const float dz = slab.Z - tower.Z;
		CHECK(dx * dx + dz * dz == Catch::Approx(81.0f).margin(0.01f));
	}
	CHECK(previousTop < tower.Y * 2.0f);
	(void)PositionOf(store, "Beam");
	(void)PositionOf(store, "SteppingStone1");

	// The framed camera sees the spawn and the tower the spiral climbs.
	const auto *active = store.Resource<engine::scene::ActiveCamera>();
	REQUIRE(active != nullptr);
	const Entity camera = active->Entity;
	CHECK(store.InstanceNameOf(camera) == Name("PlaygroundCamera"));
	const auto *eye = store.Get<engine::scene::Transform>(camera);
	REQUIRE(eye != nullptr);
	const engine::core::Vector3 look = eye->Frame.LookVector();
	CHECK((spawn - eye->Frame.Position).Unit().Dot(look) > 0.8f);
	CHECK((tower - eye->Frame.Position).Unit().Dot(look) > 0.8f);

	// Once the local player has a character, the camera follows it.
	const auto *local = store.Resource<engine::scene::LocalPlayer>();
	REQUIRE(local != nullptr);
	const Entity character = engine::scene::LoadCharacter(store, local->Instance);
	REQUIRE(character != NULL_ENTITY);
	const auto *rig = store.Get<engine::scene::Character>(character);
	REQUIRE(rig != nullptr);
	for (int tick = 0; tick < 3; tick++)
		systems.Tick(store, TICK);
	const auto *subject = store.Get<engine::scene::CameraSubject>(camera);
	REQUIRE(subject != nullptr);
	CHECK(subject->Target == rig->Humanoid);
}
