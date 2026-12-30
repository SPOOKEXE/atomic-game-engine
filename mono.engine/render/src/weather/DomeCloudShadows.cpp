#include "weather/DomeCloudShadows.hpp"

#include "EnvironmentModes.hpp"
#include "pipeline/RenderCounters.hpp"
#include "sky/PlanetClouds.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <algorithm>
#include <bit>
#include <cmath>

namespace engine::render {
	namespace {
		// Reach of the noise shell at `height` through it, in unscaled shell units.
		// `DomeCloudRadius` in `environment-clouds.glsl`, before the cell size.
		float ShellReach(float height) {
			return 10.0f + height * 24.0f;
		}

		// Wind speed to noise cells per second, as `environment-clouds.comp` drifts the sky.
		constexpr double WIND_CELLS_PER_METRE = 0.001;
	}

	bool DomeCloudCastsShadow(const scene::Environment &environment) {
		const auto &settings = environment.Weather;
		return EnvironmentModesOf(environment).Clouds == 2 && settings.ShadowsEnabled &&
			   settings.ShadowStrength > 0 && settings.ShadowDistanceMetres > 0 &&
			   environment.CloudLayer.Density > 0 && environment.CloudLayer.Cover > 0;
	}

	bool CloudCastsShadow(const scene::Environment &environment) {
		const auto &weather = environment.Weather;
		return DomeCloudCastsShadow(environment) || PlanetCloudCastsShadow(environment) ||
			   (environment.HasWeatherCompute && weather.Enabled && environment.HasClouds &&
				weather.ShadowsEnabled && weather.ShadowStrength > 0 && weather.ShadowDistanceMetres > 0 &&
				environment.CloudLayer.Density > 0 && environment.CloudLayer.Cover > 0);
	}

	DomeCloudShadowPlan BuildDomeCloudShadowPlan(
		const scene::Environment &environment,
		core::Vector3 sunDirection,
		std::span<const WeatherResidencyView> views
	) {
		DomeCloudShadowPlan plan;
		if (!DomeCloudCastsShadow(environment)) return plan;
		const auto &layer = environment.CloudLayer;
		const auto &volume = environment.CloudVolume;
		const float metres = DOME_CLOUD_ALTITUDE_METRES / ShellReach(volume.Height + volume.Thickness * 0.5f);
		scene::WeatherCompute settings = environment.Weather;
		settings.BaseHeightMetres = ShellReach(volume.Height) * metres;
		settings.ThicknessMetres = volume.Thickness * 24.0f * metres;
		const float cell = volume.CellSize * metres;
		float texel = 0.0f;
		for (;;) {
			plan.Map = PlaceCloudShadow(settings, sunDirection, views);
			if (!plan.Map.Enabled) return plan;
			texel = plan.Map.Lighting.Regions[0].z * 2.0f / float(plan.Map.Resolution);
			if (texel <= cell * 0.5f || plan.Map.Cascades == WEATHER_SHADOW_CASCADES) break;
			settings.ShadowCascades = plan.Map.Cascades + 1;
		}

		const float heading = std::hypot(layer.WindDirection.X, layer.WindDirection.Y);
		glm::vec2 wind{heading > 0 ? layer.WindDirection.X / heading : 1.0f, 0.0f};
		if (heading > 0) wind.y = layer.WindDirection.Y / heading;
		const double cellsPerSecond = double(layer.WindSpeed) * WIND_CELLS_PER_METRE;
		double drift = 0;
		if (cellsPerSecond > 0 && std::isfinite(environment.CloudTime)) {
			const double interval =
				std::max(double(settings.ShadowUpdateSeconds), texel * 0.25 / (cellsPerSecond * cell));
			drift = std::floor(environment.CloudTime / interval) * interval * cellsPerSecond;
		}
		wind *= float(drift);

		plan.Uniforms = {
			.Lighting = plan.Map.Lighting,
			.Shape = {volume.CellSize, volume.Detail, volume.Height, volume.Thickness},
			.Look = {layer.Cover, layer.Density, wind.x, wind.y},
			.Scale = {cell, 0.0f, 0.0f, 0.0f},
			.Quality = {plan.Map.Resolution, plan.Map.Cascades, volume.Steps, volume.Seed},
			.Shader = {static_cast<uint32_t>(volume.Shader), 0u, 0u, 0u},
		};
		uint64_t signature = scene::MixSignature(0x646f6d6573686164ull, plan.Uniforms.Shader.x);
		for (const auto vector : {plan.Uniforms.Shape, plan.Uniforms.Look, plan.Uniforms.Scale})
			for (int lane = 0; lane < 4; ++lane)
				signature = scene::MixSignature(signature, std::bit_cast<uint32_t>(vector[lane]));
		for (int lane = 0; lane < 4; ++lane)
			signature = scene::MixSignature(signature, plan.Uniforms.Quality[lane]);
		plan.Map.Signature = FoldCloudShadowPlacement(signature, plan.Map);
		return plan;
	}

	bool RecordDomeCloudShadows(
		SDL_GPUCommandBuffer *command,
		SDL_GPUComputePipeline *pipeline,
		SDL_GPUTexture *destination,
		const DomeCloudShadowPlan &plan
	) {
		ENGINE_PROFILE_CAT("painted cloud shadows", core::ProfileCategory::Weather);
		ENGINE_DELTA("render.weather.shadows.dome");
		if (!command || !pipeline || !destination || !plan.Map.Enabled) return false;
		SDL_GPUStorageTextureReadWriteBinding output{};
		output.texture = destination;
		output.cycle = true;
		auto *pass = SDL_BeginGPUComputePass(command, &output, 1, nullptr, 0);
		if (!pass) return false;
		SDL_BindGPUComputePipeline(pass, pipeline);
		SDL_PushGPUComputeUniformData(command, 0, &plan.Uniforms, sizeof(plan.Uniforms));
		const uint32_t resolution = plan.Map.Resolution;
		SDL_DispatchGPUCompute(pass, (resolution + 7) / 8, (resolution * plan.Map.Cascades + 7) / 8, 1);
		SDL_EndGPUComputePass(pass);
		Count(RenderCounter::WeatherShadowDispatches, 1);
		Count(RenderCounter::WeatherShadowTexels, uint64_t(resolution) * resolution * plan.Map.Cascades);
		return true;
	}
}
