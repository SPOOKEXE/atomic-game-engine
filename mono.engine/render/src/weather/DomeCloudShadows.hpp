#pragma once

// The sun shadow of a `CloudCompute` painted on the sky image. Such a cloud has
// no place in the world, so its shadow is given one: the opacity the sky draws
// over the sun, on a layer at `DOME_CLOUD_ALTITUDE_METRES` that stays put as the
// viewer moves. The map is laid out and read as the weather's is.

#include "weather/WeatherShadows.hpp"

#include <engine/scene/environment/Atmosphere.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/vec4.hpp>

#include <span>

namespace engine::render {

	// How high a painted cloud is taken to be. It sets how large its shadows are.
	inline constexpr float DOME_CLOUD_ALTITUDE_METRES = 2000.0f;

	// `Pass` in `environment-cloud-shadow.comp`.
	struct DomeCloudShadowUniforms {
		WeatherShadowLightingUniforms Lighting;
		// Cell size, detail, height and thickness.
		glm::vec4 Shape{};
		// Cover, density and the X/Z wind in noise cells.
		glm::vec4 Look{};
		// x: ground metres one noise cell spans.
		glm::vec4 Scale{};
		// Texels along a cascade, cascades, march steps and seed.
		glm::uvec4 Quality{};
		// x: `scene::CloudComputeShader`.
		glm::uvec4 Shader{};
	};
	static_assert(sizeof(DomeCloudShadowUniforms) == 192);

	struct DomeCloudShadowPlan {
		WeatherShadowPlan Map;
		DomeCloudShadowUniforms Uniforms;
	};

	// Whether the drawn cloud is painted on the sky and casts a shadow.
	[[nodiscard]] bool DomeCloudCastsShadow(const scene::Environment &environment);

	// Whether the drawn cloud, painted or a weather field, casts a shadow.
	[[nodiscard]] bool CloudCastsShadow(const scene::Environment &environment);

	// Plans the map around `views`. Cascades are added to the authored count until
	// the finest resolves the cloud's noise. Drift is redrawn no more often than
	// the authored update rate and only once it would show.
	[[nodiscard]] DomeCloudShadowPlan BuildDomeCloudShadowPlan(
		const scene::Environment &environment,
		core::Vector3 sunDirection,
		std::span<const WeatherResidencyView> views
	);

	[[nodiscard]] bool RecordDomeCloudShadows(
		SDL_GPUCommandBuffer *command,
		SDL_GPUComputePipeline *pipeline,
		SDL_GPUTexture *destination,
		const DomeCloudShadowPlan &plan
	);
}
