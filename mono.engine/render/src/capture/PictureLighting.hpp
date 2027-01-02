#pragma once

// What `picture-lighting.glsl` reads: the light of a picture the forward shaders
// drew, for the passes that add to one.

#include "RenderTypes.hpp"
#include "sky/AirModel.hpp"

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <array>

namespace engine::render {

	// Its uniform block.
	struct PictureLightUniforms {
		PassUnclip ClipToEye;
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
		PlaceRows Place;
	};
	static_assert(
		sizeof(PictureLightUniforms) == 384 + sizeof(PlaceRows),
		"std140 layout of picture-lighting.glsl's block"
	);

	// The one block the ground reads both from, and what it adds.
	struct PictureGroundUniforms {
		PictureLightUniforms Light;
		LightUniforms Lamps;
		// xyz: the eye its places are from. w: whether it is tone mapped as it is drawn.
		glm::vec4 Ground{};
	};
	static_assert(
		sizeof(PictureGroundUniforms) == sizeof(PictureLightUniforms) + (3 * 16 + 2) * sizeof(glm::vec4),
		"std140 layout of picture-lighting.glsl's block for the ground"
	);

	// The blocks and images one picture is lit from.
	struct PictureLighting {
		PictureLightUniforms Uniforms;
		const LightUniforms *Lights = nullptr;
		SDL_GPUTextureSamplerBinding Shadow{};
		SDL_GPUTextureSamplerBinding Clouds{};
		// The sun's wide maps, for a pass that defines `PORTAL_BEAM_SAMPLER_BINDING`.
		SDL_GPUTextureSamplerBinding WideSun{};

		// Binds the images as plants and impostors read them, after `own` images that the
		// pass has itself. It has the wide maps' block already, from `PrimeScenePass`.
		void BindAfter(uint32_t own, SDL_GPURenderPass *pass) const {
			const std::array images{Shadow, WideSun, Clouds};
			SDL_BindGPUFragmentSamplers(pass, own, images.data(), Uint32(images.size()));
		}

		void Push(SDL_GPUCommandBuffer *command) const {
			SDL_PushGPUFragmentUniformData(command, 0, &Uniforms, sizeof(Uniforms));
			SDL_PushGPUFragmentUniformData(command, 1, Lights, sizeof(*Lights));
		}
	};
}
