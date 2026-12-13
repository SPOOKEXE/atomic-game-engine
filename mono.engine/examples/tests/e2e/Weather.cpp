// The weather scene is executable asset coverage for local fog volumes,
// computed environment providers, weather transitions and the control surface.

#include <engine/core/Paths.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/DemosLoader.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/gui/Input.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Volume.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/environment/LightingEffects.hpp>
#include <engine/scene/environment/PhysicalParticleField.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/scene/environment/WeatherCompute.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/weather/Consumers.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.examples.e2e.weather")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scripthost.scripting")
TEST_DEPENDS("engine.weather.consumers")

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

	engine::ecs::Entity NamedInstance(engine::ecs::Store &store, std::string_view name) {
		engine::ecs::Entity found;
		store.EachEntity([&](engine::ecs::Entity entity) {
			if (store.InstanceNameOf(entity) == engine::core::Name(name)) found = entity;
		});
		return found;
	}
	bool HasNamedInstance(engine::ecs::Store &store, std::string_view name) {
		return NamedInstance(store, name) != engine::ecs::NULL_ENTITY;
	}

	void ActivateControl(
		engine::ecs::Store &store, engine::script::Runtime &runtime, std::string_view name, double seconds = 0
	) {
		// A click is client input: the player's client script forwards it to
		// the scene script by the button's name, which is what this does.
		REQUIRE(NamedInstance(store, name) != engine::ecs::NULL_ENTITY);
		const std::string forward =
			"game:GetService('ReplicatedStorage').WeatherControl:FireServer('" + std::string(name) + "')";
		INFO(runtime.LastError());
		REQUIRE(runtime.Run(forward));
		const bool completed = runtime.Heartbeat(seconds);
		INFO(runtime.LastError());
		REQUIRE(completed);
		// Attribute changes from the click reach client listeners at the next script barrier.
		const bool delivered = runtime.Heartbeat(0);
		INFO(runtime.LastError());
		REQUIRE(delivered);
	}

	engine::core::CFrame CameraFrame(const engine::ecs::Store &store, engine::ecs::Entity camera) {
		engine::ecs::AttributeValue value;
		REQUIRE(engine::ecs::GetAttribute(store, camera, engine::core::Name("CFrame"), value));
		REQUIRE(value.Type == engine::ecs::PropertyType::CFrame);
		return value.CFrame;
	}

	engine::core::CFrame ActiveCameraFrame(const engine::ecs::Store &store) {
		const auto *active = store.Resource<engine::scene::ActiveCamera>();
		REQUIRE(active);
		const auto *transform = store.Get<engine::scene::Transform>(active->Entity);
		REQUIRE(transform);
		return transform->Frame;
	}
}

TEST_CASE("weather controls select six recipes and reachable layer views", "[examples][weather]") {
	const StagedAssets assets;
	engine::ecs::Store store("weather.presets");
	engine::ecs::Scheduler systems;
	engine::script::RuntimeLimits limits;
	limits.Role = engine::script::HostRole::OfBoth();
	std::shared_ptr<engine::script::Runtime> runtime;
	std::string error;
	INFO(error);
	REQUIRE(
		engine::examples::LoadScene(
			store, systems, engine::examples::ExamplePath("Weather.luau"), error, &runtime, &limits
		)
	);
	REQUIRE(runtime);
	const auto provider = NamedInstance(store, "Weather Clouds");
	// The weather only computes; this cloud layer draws its field with its own look.
	const auto layer = NamedInstance(store, "Weather Cloud Layer");
	REQUIRE(layer != engine::ecs::NULL_ENTITY);
	REQUIRE(provider != engine::ecs::NULL_ENTITY);
	// Hail that lands is its own piece, stepped on the weather's clock.
	const auto hail = NamedInstance(store, "Weather Hail");
	REQUIRE(hail != engine::ecs::NULL_ENTITY);
	const auto *hailSource = store.Get<engine::scene::PhysicalParticleSource>(hail);
	REQUIRE(hailSource);
	CHECK(hailSource->Source == provider);
	CHECK(hailSource->Channel == engine::scene::ParticleChannel::Hail);
	const auto templates = store.FindFirstChild(store.FindFirstRoot("StarterPlayer"), "StarterPlayerScripts");
	const auto camera = store.FindFirstChild(templates, "DemoCamera");
	REQUIRE(camera != engine::ecs::NULL_ENTITY);
	const auto *active = store.Resource<engine::scene::ActiveCamera>();
	REQUIRE(active);
	const auto activeCamera = active->Entity;
	CHECK(engine::ecs::Store::IsPredicted(activeCamera));
	CHECK(engine::ecs::IsClientLocalInstance(store, activeCamera));
	CHECK(ActiveCameraFrame(store).Position == CameraFrame(store, camera).Position);
	engine::ecs::AttributeValue farPlane;
	REQUIRE(engine::ecs::GetAttribute(store, camera, engine::core::Name("FarPlaneZ"), farPlane));
	REQUIRE(farPlane.Type == engine::ecs::PropertyType::Double);
	CHECK(farPlane.Double == 6000);
	const auto *initial = store.Get<engine::scene::WeatherCompute>(provider);
	const auto *lens = store.Get<engine::scene::Camera>(activeCamera);
	REQUIRE(initial);
	REQUIRE(lens);
	const auto groundFrame = ActiveCameraFrame(store);
	// An upper-frame ray must reach the middle of the finite cloud layer before leaving its bounds.
	const auto upperRay = groundFrame.VectorToWorldSpace(
		engine::core::Vector3{0, std::tan(lens->FieldOfViewRadians * .5f) * .9f, -1}.Unit()
	);
	REQUIRE(upperRay.Y > 0);
	const float layerMiddle = initial->BaseHeightMetres + initial->ThicknessMetres * .5f;
	const float distance = (layerMiddle - groundFrame.Position.Y) / upperRay.Y;
	const engine::core::AABB cloudBounds{
		{-initial->ExtentMetres.X * .5f, initial->BaseHeightMetres, -initial->ExtentMetres.Z * .5f},
		{initial->ExtentMetres.X * .5f,
		 initial->BaseHeightMetres + initial->ThicknessMetres,
		 initial->ExtentMetres.Z * .5f}
	};
	CHECK(
		(distance > 0 && distance < lens->FarPlane &&
		 cloudBounds.Contains(groundFrame.Position + upperRay * distance))
	);
	using CloudShader = engine::scene::CloudComputeShader;
	struct Preset {
		const char *Button;
		float Wind;
		float Precipitation;
		float Lightning;
		float BaseHeight;
		float Thickness;
		uint32_t FeatureCells;
		float Temperature;
		float Vapour;
		float Ice;
		float Hail;
		float Lift;
		float Coverage;
		float Cover;
		float Density;
		CloudShader Shader;
	};
	bool aboveSelected = false;
	for (const Preset &preset :
		 {Preset{
			  "Weather Preset CLEAR",
			  4,
			  0,
			  0,
			  768,
			  384,
			  8,
			  20,
			  .005f,
			  0,
			  0,
			  .1f,
			  .34f,
			  .22f,
			  .35f,
			  CloudShader::Cumulus
		  },
		  Preset{
			  "Weather Preset SCATTERED CUMULUS",
			  6,
			  0,
			  0,
			  960,
			  640,
			  8,
			  16,
			  .016f,
			  0,
			  0,
			  1.8f,
			  .46f,
			  .54f,
			  .48f,
			  CloudShader::Cumulus
		  },
		  Preset{
			  "Weather Preset OVERCAST STRATUS",
			  13,
			  38,
			  .25f,
			  768,
			  512,
			  32,
			  15,
			  .015f,
			  .04f,
			  .02f,
			  2,
			  .92f,
			  .9f,
			  .85f,
			  CloudShader::Stratus
		  },
		  Preset{
			  "Weather Preset TOWERING STORM",
			  24,
			  150,
			  1.4f,
			  896,
			  1024,
			  32,
			  13,
			  .016f,
			  .24f,
			  .6f,
			  5,
			  .96f,
			  .96f,
			  .96f,
			  CloudShader::Storm
		  },
		  Preset{
			  "Weather Preset WISPY ICE",
			  10,
			  8,
			  0,
			  2304,
			  512,
			  16,
			  -28,
			  .004f,
			  .96f,
			  0,
			  .2f,
			  .4f,
			  .38f,
			  .24f,
			  CloudShader::Stratus
		  },
		  Preset{
			  "Weather Preset GROUND FOG",
			  1.5f,
			  0,
			  0,
			  128,
			  256,
			  8,
			  17,
			  .014f,
			  0,
			  0,
			  0,
			  .14f,
			  .12f,
			  .1f,
			  CloudShader::Stratus
		  }}) {
		CAPTURE(preset.Button);
		const auto *previous = store.Get<engine::scene::Clouds>(layer);
		REQUIRE(previous);
		const auto previousClouds = *previous;
		ActivateControl(store, *runtime, preset.Button, .05);
		const auto *weather = store.Get<engine::scene::WeatherCompute>(provider);
		REQUIRE(weather);
		CHECK(weather->WindMetresPerSecond.Magnitude() == Catch::Approx(preset.Wind));
		CHECK(weather->WindMetresPerSecond.Y == 0);
		CHECK(weather->PrecipitationRate == Catch::Approx(preset.Precipitation));
		CHECK(weather->LightningRate == Catch::Approx(preset.Lightning));
		CHECK(weather->BaseHeightMetres == Catch::Approx(preset.BaseHeight));
		CHECK(weather->ThicknessMetres == Catch::Approx(preset.Thickness));
		CHECK(weather->FeatureCells == preset.FeatureCells);
		CHECK(weather->BaseTemperatureCelsius == Catch::Approx(preset.Temperature));
		CHECK(weather->TemperatureLapseCelsiusPerKilometre == Catch::Approx(6.5f));
		CHECK(weather->VapourMixingRatio == Catch::Approx(preset.Vapour));
		CHECK(weather->IceFraction == Catch::Approx(preset.Ice));
		CHECK(weather->HailIntensity == Catch::Approx(preset.Hail));
		CHECK(weather->LiftMetresPerSecond == Catch::Approx(preset.Lift));
		CHECK(weather->Coverage == Catch::Approx(preset.Coverage));
		CHECK((weather->ExtentMetres == engine::core::Vector3{2048, 1024, 2048}));
		const auto compiled = engine::weather::Compile(*weather);
		REQUIRE(compiled);
		const auto time =
			engine::weather::ResolveTime(engine::weather::InitialAnchor(compiled->Definition, 0), 0);
		REQUIRE(time);
		const auto sample = engine::weather::SampleConsumers(*compiled, *time, *weather, {0, 2, 0}, 0);
		REQUIRE(sample);
		const auto &precipitation = sample->Precipitation;
		// Storm cells decide how much of the rate falls here, and some of the rain evaporates.
		const float share =
			float(engine::weather::PrecipitationCode(compiled->Definition, *time, 0, 0)) / 255;
		CHECK(
			precipitation.LiquidMillimetresPerHour / (1 - precipitation.EvaporatedFraction) +
				precipitation.SnowMillimetresPerHour + precipitation.HailMillimetresPerHour ==
			Catch::Approx(preset.Precipitation * share)
		);
		if (std::string_view(preset.Button) == "Weather Preset WISPY ICE") {
			CHECK(precipitation.SnowMillimetresPerHour > 0);
			CHECK(precipitation.LiquidMillimetresPerHour == 0);
			CHECK(precipitation.HailMillimetresPerHour == 0);
		}
		if (std::string_view(preset.Button) == "Weather Preset GROUND FOG")
			CHECK(sample->FogExtinctionPerMetre > 0);
		// Only the storm has layered air, with cells, outflow and a front in it.
		const bool storm = preset.Shader == CloudShader::Storm;
		CHECK(weather->SoundingLevels == (storm ? 4u : 0u));
		CHECK((weather->CellStrength > 0) == storm);
		CHECK((weather->ColdPoolCelsius > 0) == storm);
		CHECK((weather->FrontDropCelsius > 0) == storm);
		CHECK((weather->RainEvaporation > 0) == storm);
		if (storm) CHECK(weather->Levels[3].TemperatureCelsius == -28);
		// Hail lands only in the storm.
		const auto *hailField = store.Get<engine::scene::PhysicalParticleField>(hail);
		REQUIRE(hailField);
		CHECK(hailField->Enabled == (preset.Shader == CloudShader::Storm));
		const bool scattered = std::string_view(preset.Button) == "Weather Preset SCATTERED CUMULUS";
		const bool overcast = std::string_view(preset.Button) == "Weather Preset OVERCAST STRATUS";
		const bool thinIce = std::string_view(preset.Button) == "Weather Preset WISPY ICE";
		if (scattered || overcast || thinIce) {
			const int32_t cellsX =
				static_cast<int32_t>(std::ceil(weather->ExtentMetres.X / weather->CellSizeMetres));
			const int32_t cellsZ =
				static_cast<int32_t>(std::ceil(weather->ExtentMetres.Z / weather->CellSizeMetres));
			const uint32_t cellsY = compiled->Definition.ThicknessCells;
			const size_t count = size_t(cellsX) * cellsZ * cellsY;
			REQUIRE(count <= 10240);
			std::vector<engine::weather::CellCoordinate> coordinates;
			coordinates.reserve(count);
			for (int32_t z = -cellsZ / 2; z < cellsZ / 2; ++z)
				for (int32_t x = -cellsX / 2; x < cellsX / 2; ++x)
					for (uint32_t y = 0; y < cellsY; ++y)
						coordinates.push_back({x, compiled->Definition.BaseCell + int32_t(y), z});
			std::vector<engine::weather::EncodedCell> cells(coordinates.size());
			for (const uint64_t tick : {0, 100, 500}) {
				const auto fieldTime = engine::weather::ResolveTime(
					engine::weather::InitialAnchor(compiled->Definition, 0), tick
				);
				REQUIRE(fieldTime);
				REQUIRE(engine::weather::EvaluateBatch(compiled->Definition, *fieldTime, coordinates, cells));
				size_t occupied = 0;
				size_t occupiedColumns = 0;
				uint8_t maximum = 0;
				for (size_t column = 0; column < cells.size(); column += cellsY) {
					bool hasCloud = false;
					for (uint32_t y = 0; y < cellsY; ++y) {
						const uint8_t density = cells[column + y].Codes[0];
						occupied += density != 0;
						hasCloud |= density != 0;
						maximum = std::max(maximum, density);
					}
					occupiedColumns += hasCloud;
				}
				CAPTURE(tick, occupied, occupiedColumns, maximum);
				// Sample named shapes at startup, five seconds and twenty-five seconds without a camera.
				CHECK(occupied > 0);
				CHECK(occupiedColumns > 0);
				if (scattered) {
					CHECK(occupied >= count / 100);
					CHECK(occupied <= count * 3 / 4);
					CHECK(occupiedColumns < size_t(cellsX) * cellsZ);
					CHECK(maximum >= 12);
				} else if (overcast) {
					CHECK(occupiedColumns >= size_t(cellsX) * cellsZ * 3 / 4);
					CHECK(maximum >= 8);
				} else {
					CHECK(occupied < count / 2);
					CHECK(occupiedColumns < size_t(cellsX) * cellsZ);
				}
			}
		}
		const auto *shape = store.Get<engine::scene::CloudCompute>(layer);
		REQUIRE(shape);
		CHECK(shape->Shader == preset.Shader);
		const auto *clouds = store.Get<engine::scene::Clouds>(layer);
		REQUIRE(clouds);
		const auto approaches = [](float previous, float actual, float target) {
			if (std::abs(previous - target) < 1e-6f)
				CHECK(actual == Catch::Approx(target));
			else
				CHECK(std::abs(actual - target) < std::abs(previous - target));
		};
		approaches(previousClouds.Cover, clouds->Cover, preset.Cover);
		approaches(previousClouds.Density, clouds->Density, preset.Density);

		const float centre = preset.BaseHeight + preset.Thickness * .5f;
		const float top = preset.BaseHeight + preset.Thickness;
		if (aboveSelected) {
			CHECK(CameraFrame(store, camera).Position.Y == Catch::Approx(top + 500));
			CHECK(ActiveCameraFrame(store).Position.Y == Catch::Approx(top + 500));
		}
		ActivateControl(store, *runtime, "Weather Scene Inside Clouds");
		const auto inside = CameraFrame(store, camera);
		CHECK(inside.Position.Y == Catch::Approx(centre));
		CHECK(inside.Position.Y > preset.BaseHeight);
		CHECK(inside.Position.Y < top);
		CHECK(inside.Position.X == 0);
		CHECK(inside.Position.Z == 700);
		CHECK(inside.LookVector().Y == Catch::Approx(0));
		CHECK(ActiveCameraFrame(store).Position == inside.Position);
		CHECK(ActiveCameraFrame(store).LookVector().Dot(inside.LookVector()) == Catch::Approx(1));
		ActivateControl(store, *runtime, "Weather Scene Above Clouds");
		const auto above = CameraFrame(store, camera);
		CHECK(above.Position.Y == Catch::Approx(top + 500));
		CHECK(above.LookVector().Y < 0);
		CHECK(ActiveCameraFrame(store).Position == above.Position);
		CHECK(ActiveCameraFrame(store).LookVector().Dot(above.LookVector()) == Catch::Approx(1));
		CHECK(store.Resource<engine::scene::ActiveCamera>()->Entity == activeCamera);
		CHECK((above.Position - engine::core::Vector3{0, centre, 0}).Magnitude() < farPlane.Double);
		aboveSelected = true;
	}
	const auto modeButton = NamedInstance(store, "Weather Stateful Checkpoint");
	REQUIRE(modeButton != engine::ecs::NULL_ENTITY);
	for (const auto expected :
		 {engine::scene::WeatherMode::Stateful, engine::scene::WeatherMode::Procedural}) {
		ActivateControl(store, *runtime, "Weather Stateful Checkpoint");
		CHECK(store.Get<engine::scene::WeatherCompute>(provider)->Mode == expected);
	}
	ActivateControl(store, *runtime, "Weather Scene Roof");
	CHECK(store.Get<engine::scene::WeatherCompute>(provider)->PrecipitationRate == Catch::Approx(38));
	CHECK(CameraFrame(store, camera).Position.Y == Catch::Approx(9));
	CHECK(ActiveCameraFrame(store).Position.Y == Catch::Approx(9));
	ActivateControl(store, *runtime, "Weather Scene Storm");
	CHECK(store.Get<engine::scene::WeatherCompute>(provider)->StormIntensity == Catch::Approx(.88f));
	CHECK(CameraFrame(store, camera).Position.Y == Catch::Approx(18));
	CHECK(ActiveCameraFrame(store).Position.Y == Catch::Approx(18));
	const engine::core::CFrame moved(engine::core::Vector3{12, 29, 31});
	store.Set(activeCamera, engine::scene::Transform{moved});
	REQUIRE(runtime->Heartbeat(.05));
	CHECK(ActiveCameraFrame(store).Position == moved.Position);
	ActivateControl(store, *runtime, "Weather Scene Inside Clouds");
	CHECK(ActiveCameraFrame(store).Position == CameraFrame(store, camera).Position);
}

TEST_CASE(
	"the weather scene authors WeatherCompute and local volumetric fog", "[examples][weather][volume]"
) {
	const StagedAssets assets;
	const engine::examples::DemosLoader demos;
	CHECK(demos.Find(engine::examples::DemoKind::Script, "Weather.luau").has_value());

	engine::ecs::Store store("weather");
	engine::ecs::Scheduler systems;
	std::string error;
	INFO(error);
	REQUIRE(
		engine::examples::LoadScene(store, systems, engine::examples::ExamplePath("Weather.luau"), error)
	);

	const engine::scene::WorldLighting lighting = engine::scene::LightingOf(store);
	CHECK(lighting.FogStart == Catch::Approx(1000000000.0f));
	CHECK(lighting.FogEnd == Catch::Approx(1000001024.0f));
	CHECK(lighting.BloomThreshold == Catch::Approx(0.8f));
	CHECK(lighting.BloomIntensity == Catch::Approx(1.0f));
	CHECK(lighting.BloomRadius == Catch::Approx(8.0f));
	CHECK(lighting.DepthOfFieldFocusDistance == Catch::Approx(92.0f));
	CHECK(lighting.DepthOfFieldFocusRange == Catch::Approx(34.0f));
	CHECK(lighting.DepthOfFieldRadius == Catch::Approx(7.0f));
	CHECK(lighting.DepthOfFieldIntensity == Catch::Approx(0.54f));
	CHECK(lighting.GodRayThreshold == Catch::Approx(0.72f));
	CHECK(lighting.GodRayRadius == Catch::Approx(72.0f));
	CHECK(lighting.GodRayIntensity == Catch::Approx(0.68f));
	size_t bloomCount = 0;
	store.Each<const engine::scene::BloomEffect>([&](engine::ecs::Entity, const auto &effect) {
		bloomCount++;
		CHECK(effect.Enabled);
		CHECK(effect.Threshold == Catch::Approx(0.8f));
		CHECK(effect.Intensity == Catch::Approx(1.0f));
		CHECK(effect.Radius == Catch::Approx(8.0f));
	});
	CHECK(bloomCount == 1);
	size_t depthOfFieldCount = 0;
	store.Each<const engine::scene::DepthOfFieldEffect>([&](engine::ecs::Entity, const auto &effect) {
		depthOfFieldCount++;
		CHECK(effect.Enabled);
		CHECK(effect.FocusDistance == Catch::Approx(92.0f));
		CHECK(effect.FocusRange == Catch::Approx(34.0f));
		CHECK(effect.Radius == Catch::Approx(7.0f));
		CHECK(effect.Intensity == Catch::Approx(0.54f));
	});
	CHECK(depthOfFieldCount == 1);
	size_t godRaysCount = 0;
	store.Each<const engine::scene::GodRaysEffect>([&](engine::ecs::Entity, const auto &effect) {
		godRaysCount++;
		CHECK(effect.Enabled);
		CHECK(effect.Threshold == Catch::Approx(0.72f));
		CHECK(effect.Radius == Catch::Approx(72.0f));
		CHECK(effect.Intensity == Catch::Approx(0.68f));
	});
	CHECK(godRaysCount == 1);
	size_t fogCount = 0;
	store.Each<const engine::scene::FogEffect>([&](engine::ecs::Entity, const auto &) { fogCount++; });
	CHECK(fogCount == 0);
	CHECK(lighting.EnvironmentState.HasAtmosphereCompute);
	CHECK(lighting.EnvironmentState.HasClouds);
	CHECK(lighting.EnvironmentState.HasWeatherCompute);
	CHECK(lighting.EnvironmentState.Skybox == engine::scene::SkyboxSource::Compute);
	CHECK(lighting.EnvironmentState.Weather.Mode == engine::scene::WeatherMode::Procedural);
	CHECK(lighting.EnvironmentState.Weather.LayerName == engine::core::Name("weather-demo"));
	CHECK(lighting.EnvironmentState.Weather.CellSizeMetres == Catch::Approx(64.0f));
	CHECK(lighting.EnvironmentState.Weather.BaseHeightMetres == Catch::Approx(768.0f));
	CHECK(lighting.EnvironmentState.Weather.ThicknessMetres == Catch::Approx(512.0f));
	CHECK((lighting.EnvironmentState.Weather.ExtentMetres == engine::core::Vector3{2048, 1024, 2048}));
	CHECK(lighting.EnvironmentState.Weather.Coverage == Catch::Approx(0.92f));
	CHECK(lighting.EnvironmentState.Weather.FogStrength == Catch::Approx(0.48f));
	CHECK(lighting.EnvironmentState.Weather.PrecipitationRate == Catch::Approx(38.0f));
	CHECK(lighting.EnvironmentState.Weather.WindMetresPerSecond.Magnitude() == Catch::Approx(13.0f));
	CHECK(lighting.EnvironmentState.Weather.AtmosphereDensityStrength == Catch::Approx(0.42f));
	CHECK(lighting.EnvironmentState.Weather.AtmosphereHazeStrength == Catch::Approx(0.55f));
	CHECK(lighting.EnvironmentState.Weather.AtmosphereGlareSuppression == Catch::Approx(0.38f));
	// Shadows come from the cloud layer's `CloudShadows` child.
	CHECK(lighting.EnvironmentState.Weather.ShadowsEnabled);
	CHECK(lighting.EnvironmentState.Weather.ShadowCascades == 2);
	CHECK(lighting.EnvironmentState.Weather.ShadowStrength == Catch::Approx(0.72f));

	size_t weatherLayerCount = 0;
	store.Each<const engine::scene::WeatherCompute>([&](engine::ecs::Entity provider,
														const engine::scene::WeatherCompute &weather) {
		weatherLayerCount++;
		CHECK(store.InstanceNameOf(provider) == engine::core::Name("Weather Clouds"));
		CHECK(
			engine::ecs::Classes::Describe(store.ClassOf(provider)).Parent ==
			engine::ecs::Classes::Find(engine::core::Name("CloudCompute"))
		);
		CHECK(store.Has<engine::scene::Clouds>(provider));
		CHECK(store.Has<engine::scene::CloudCompute>(provider));
		CHECK(weather.Mode == engine::scene::WeatherMode::Procedural);
		CHECK(weather.TickRate == 20);
		CHECK(weather.MaximumResidentBricks == 512);
		CHECK_FALSE(weather.Paused);
	});
	CHECK(weatherLayerCount == 1);

	size_t volumeCount = 0;
	bool hasSquashedEllipsoid = false;
	store.Each<const engine::scene::Volume>([&](engine::ecs::Entity, const engine::scene::Volume &volume) {
		volumeCount++;
		hasSquashedEllipsoid = hasSquashedEllipsoid ||
							   (volume.Shape == engine::scene::VolumeShape::Ellipsoid &&
								volume.HalfExtent.Y < volume.HalfExtent.X && volume.NoiseStrength > 0.7f);
	});
	CHECK(volumeCount == 2);
	CHECK(hasSquashedEllipsoid);
	CHECK(HasNamedInstance(store, "Weather Valley East Ridge"));
	CHECK(HasNamedInstance(store, "Weather Valley West Ridge"));
	CHECK(HasNamedInstance(store, "Weather Precipitation Roof"));
	CHECK(HasNamedInstance(store, "Weather Roof Receiver"));
	CHECK(HasNamedInstance(store, "Weather Scene Ground"));
	CHECK(HasNamedInstance(store, "Weather Scene Inside Clouds"));
	CHECK(HasNamedInstance(store, "Weather Scene Above Clouds"));
	CHECK(HasNamedInstance(store, "Weather Scene Valley"));
	CHECK(HasNamedInstance(store, "Weather Scene Roof"));
	CHECK(HasNamedInstance(store, "Weather Scene Storm"));
	CHECK(HasNamedInstance(store, "Weather Stateful Checkpoint"));
	CHECK(HasNamedInstance(store, "Weather Pause Solver"));
}
