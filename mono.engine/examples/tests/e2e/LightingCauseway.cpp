// The causeway of the lighting suite is one golden-hour scene that carries every Lighting
// service property, the post effects, the environment compute providers, an
// optional cubemap sky and a mip probe floor. These cases check each one is
// authored, resolved by `LightingOf` and kept alive by the demo's Heartbeat.

#include "LightingSuite.hpp"

#include <engine/core/Name.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/environment/LightingEffects.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.examples.e2e.lighting-causeway")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scripthost.scripting")

using Catch::Approx;

namespace {
	struct CausewayScene : engine::examples::testing::LightingSuite {
		// The direct children of one of the scene's folders.
		std::vector<engine::ecs::Entity> ChildrenOf(std::string_view folder) const {
			std::vector<engine::ecs::Entity> children;
			const engine::ecs::Entity parent = World.FindFirstChild(Scene("Causeway"), folder);
			if (parent != engine::ecs::NULL_ENTITY) {
				World.EachChild(parent, [&](engine::ecs::Entity child) { children.push_back(child); });
			}
			return children;
		}
	};

	engine::core::Color3 Rgb(float red, float green, float blue) {
		return {red / 255.0f, green / 255.0f, blue / 255.0f};
	}

	void CheckColour(const engine::core::Color3 &actual, const engine::core::Color3 &expected) {
		CHECK(actual.R == Approx(expected.R));
		CHECK(actual.G == Approx(expected.G));
		CHECK(actual.B == Approx(expected.B));
	}
}

// One load: the Lighting service, fog and HDR effects as authored; the
// checker causeway, lanterns and sun moving under Heartbeat; then the computed
// sky swapped for the optional cubemap one.
TEST_CASE(
	"the causeway lights, fogs and skies its tiles and keeps moving", "[examples][scene][environment]"
) {
	CausewayScene scene;
	const bool loaded = scene.Load("Scene=Causeway,Panel=false");
	INFO(scene.Error);
	REQUIRE(loaded);
	{
		const auto *service = scene.World.Get<engine::scene::LightingServiceComponent>(scene.Lighting());
		REQUIRE(service != nullptr);
		CheckColour(service->Ambient, Rgb(34, 28, 36));
		CheckColour(service->OutdoorAmbient, Rgb(128, 104, 92));
		CHECK(service->Brightness == Approx(3.0f));
		CHECK(service->ClockTime == Approx(17.25f));
		CHECK(service->GeographicLatitude == Approx(34.0f));

		const engine::scene::WorldLighting lighting = engine::scene::LightingOf(scene.World);
		CheckColour(lighting.Ambient, Rgb(34, 28, 36));
		CheckColour(lighting.OutdoorAmbient, Rgb(128, 104, 92));
		// A low sun ahead of the camera, which looks down +X: light travels toward
		// -X and down, and the direct term is lit but weaker than Brightness.
		CHECK(lighting.Direction.X < -0.9f);
		CHECK(lighting.Direction.Y < 0.0f);
		CHECK(lighting.Direct.R > 0.0f);
		CHECK(lighting.Direct.R < 1.0f);

		size_t fogCount = 0;
		scene.World.Each<const engine::scene::FogEffect>([&](engine::ecs::Entity, const auto &effect) {
			fogCount++;
			CHECK(effect.Enabled);
			CheckColour(effect.Color, Rgb(214, 160, 118));
			CHECK(effect.Start == Approx(70.0f));
			CHECK(effect.End == Approx(520.0f));
		});
		CHECK(fogCount == 1);
		CheckColour(lighting.FogColor, Rgb(214, 160, 118));
		CHECK(lighting.FogStart == Approx(70.0f));
		CHECK(lighting.FogEnd == Approx(520.0f));

		size_t bloomCount = 0;
		scene.World.Each<const engine::scene::BloomEffect>([&](engine::ecs::Entity, const auto &effect) {
			bloomCount++;
			CHECK(effect.Enabled);
		});
		CHECK(bloomCount == 1);
		CHECK(lighting.BloomThreshold == Approx(1.2f));
		CHECK(lighting.BloomIntensity == Approx(0.6f));
		CHECK(lighting.BloomRadius == Approx(8.0f));

		size_t depthOfFieldCount = 0;
		scene.World.Each<const engine::scene::DepthOfFieldEffect>([&](engine::ecs::Entity,
																	  const auto &effect) {
			depthOfFieldCount++;
			CHECK(effect.Enabled);
		});
		CHECK(depthOfFieldCount == 1);
		CHECK(lighting.DepthOfFieldIntensity == Approx(0.8f));
		CHECK(lighting.DepthOfFieldFocusDistance == Approx(40.0f));
		CHECK(lighting.DepthOfFieldFocusRange == Approx(25.0f));
		CHECK(lighting.DepthOfFieldRadius == Approx(6.0f));

		size_t godRaysCount = 0;
		scene.World.Each<const engine::scene::GodRaysEffect>([&](engine::ecs::Entity, const auto &effect) {
			godRaysCount++;
			CHECK(effect.Enabled);
		});
		CHECK(godRaysCount == 1);
		CHECK(lighting.GodRayIntensity == Approx(0.5f));
		CHECK(lighting.GodRayThreshold == Approx(0.8f));
		CHECK(lighting.GodRayRadius == Approx(32.0f));
	}
	{
		// The mip probe floor: 9 x 90 tiles, each wearing the whole built-in checker.
		engine::scene::ResolveMaterials(scene.World);
		const std::vector<engine::ecs::Entity> tiles = scene.ChildrenOf("Causeway");
		CHECK(tiles.size() == 9 * 90);
		size_t checkered = 0;
		for (const engine::ecs::Entity tile : tiles) {
			const auto *surface = scene.World.Get<engine::scene::SurfaceAppearance>(tile);
			if (surface != nullptr && surface->ColourMap == engine::core::Name("engine.Checker")) checkered++;
		}
		CHECK(checkered == tiles.size());

		const std::vector<engine::ecs::Entity> lanterns = scene.ChildrenOf("Lanterns");
		REQUIRE(lanterns.size() == 512);
		for (const engine::ecs::Entity lantern : lanterns) {
			const auto *surface = scene.World.Get<engine::scene::SurfaceAppearance>(lantern);
			REQUIRE(surface != nullptr);
			CHECK(surface->EmissiveStrength > 1.0f);
		}
		const engine::ecs::Entity lamp =
			scene.World.FindFirstChild(engine::scene::WorkspaceOf(scene.World), "Lamp0_1", true);
		REQUIRE(lamp != engine::ecs::NULL_ENTITY);

		const auto *service = scene.World.Get<engine::scene::LightingServiceComponent>(scene.Lighting());
		REQUIRE(service != nullptr);
		const float clockBefore = service->ClockTime;
		const engine::core::Vector3 lanternBefore =
			scene.World.Get<engine::scene::Transform>(lanterns.front())->Frame.Position;
		const float lampBefore = scene.World.Get<engine::scene::SurfaceAppearance>(lamp)->EmissiveStrength;

		scene.Tick(90);

		// Heartbeat moved the sun later, bobbed the lanterns and breathed the lamps.
		service = scene.World.Get<engine::scene::LightingServiceComponent>(scene.Lighting());
		CHECK(service->ClockTime > clockBefore);
		CHECK(service->ClockTime < clockBefore + 0.3f);
		const engine::core::Vector3 lanternAfter =
			scene.World.Get<engine::scene::Transform>(lanterns.front())->Frame.Position;
		CHECK((lanternAfter - lanternBefore).Magnitude() > 0.01f);
		CHECK((lanternAfter - lanternBefore).Magnitude() < 2.0f);
		CHECK(
			scene.World.Get<engine::scene::SurfaceAppearance>(lamp)->EmissiveStrength != Approx(lampBefore)
		);
		CHECK(engine::scene::LightingOf(scene.World).Direct.R > 0.0f);
	}
	{
		const engine::scene::WorldLighting lighting = engine::scene::LightingOf(scene.World);
		const engine::scene::Environment &environment = lighting.EnvironmentState;
		CHECK(environment.Skybox == engine::scene::SkyboxSource::Compute);
		CHECK(environment.SkyCompute.Shader == engine::scene::SkyboxComputeShader::Sunset);
		CHECK(environment.SkyCompute.Seed == 91);
		CHECK(environment.HasAtmosphereCompute);
		CHECK(environment.AirCompute.Shader == engine::scene::AtmosphereProceduralShader::Earth);
		CHECK(environment.AirCompute.Samples == 12);
		CHECK(environment.HasClouds);
		CHECK(environment.CloudVolume.Shader == engine::scene::CloudComputeShader::Cumulus);
		CHECK(environment.CloudVolume.Steps == 28);
		CHECK(environment.CloudVolume.Seed == 73);
		CHECK(lighting.Stars.Enabled);

		// The cubemap waits in ReplicatedStorage with its six face names.
		const engine::ecs::Entity storage = scene.World.FindFirstRoot("ReplicatedStorage");
		REQUIRE(storage != engine::ecs::NULL_ENTITY);
		const engine::ecs::Entity cubemap = scene.World.FindFirstChild(storage, "Cubemap Sky", true);
		REQUIRE(cubemap != engine::ecs::NULL_ENTITY);
		const auto *faces = scene.World.Get<engine::scene::SkyboxTextures>(cubemap);
		REQUIRE(faces != nullptr);
		CHECK(faces->Front == engine::core::Name("demoassets/Lighting/image/sky/front.atex"));
		CHECK(faces->Down == engine::core::Name("demoassets/Lighting/image/sky/down.atex"));

		// The swap the header describes: the computed sky goes, the cubemap moves
		// under Lighting and wins while atmosphere and clouds stay selected.
		const engine::ecs::Entity computed = scene.World.FindFirstChild(scene.Lighting(), "Golden Sky");
		REQUIRE(computed != engine::ecs::NULL_ENTITY);
		scene.World.Destroy(computed);
		REQUIRE(scene.World.SetParent(cubemap, scene.Lighting()));
		const engine::scene::Environment swapped = engine::scene::EnvironmentOf(scene.World);
		CHECK(swapped.Skybox == engine::scene::SkyboxSource::Textures);
		CHECK(swapped.Textures.Enabled);
		CHECK(swapped.Textures.Up == engine::core::Name("demoassets/Lighting/image/sky/up.atex"));
		CHECK(swapped.HasAtmosphereCompute);
		CHECK(swapped.HasClouds);
	}
}
