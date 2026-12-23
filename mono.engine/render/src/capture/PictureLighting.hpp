#pragma once

// What `picture-lighting.glsl` reads: the light of a picture the forward shaders
// drew, for the passes that add to one.

#include "RenderTypes.hpp"

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

namespace engine::render {

	// Its uniform block.
	struct PictureLightUniforms {
		glm::mat4 ClipToEye{1.0f};
		glm::mat4 LightViewProjection{1.0f};
		// The eye, and what the pass itself makes of w.
		glm::vec4 Eye{};
		glm::vec4 Area{};
		glm::vec4 Direction{};
		glm::vec4 Direct{};
		glm::vec4 Ambient{};
		glm::vec4 OutdoorAmbient{};
		glm::vec4 FogColour{};
		glm::vec4 Fog{};
		glm::vec4 Shadow{};
		WeatherShadowLightingUniforms CloudShadow;
	};
	static_assert(sizeof(PictureLightUniforms) == 384, "std140 layout of picture-lighting.glsl's block");

	// The blocks and images one picture is lit from.
	struct PictureLighting {
		PictureLightUniforms Uniforms;
		const LightUniforms *Lights = nullptr;
		SDL_GPUTextureSamplerBinding Shadow{};
		SDL_GPUTextureSamplerBinding Clouds{};

		void Push(SDL_GPUCommandBuffer *command) const {
			SDL_PushGPUFragmentUniformData(command, 0, &Uniforms, sizeof(Uniforms));
			SDL_PushGPUFragmentUniformData(command, 1, Lights, sizeof(*Lights));
		}
	};
}
