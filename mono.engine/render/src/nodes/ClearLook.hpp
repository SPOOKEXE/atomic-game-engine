#pragma once

// Draws clear things into an image of what they take of light, in nepers. What `SunTint` and
// `EyeTint` share: the pipelines, and the colour of each run of a mesh by the rule rays have,
// `SumCover` in ray-scene.glsl.

#include "RendererAccess.hpp"
#include "pipeline/TargetPipelines.hpp"

#include <engine/scene/DrawInstance.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/vec4.hpp>

#include <cstdint>
#include <functional>
#include <span>

namespace engine::render {
	class ClearLook {
	  public:
		static constexpr SDL_GPUTextureFormat FORMAT = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;

		// One thing to draw: its place in the frame's rows and what it was made from.
		struct Thing {
			uint32_t Slot = 0;
			const scene::DrawInstance *Row = nullptr;
			// Whether it counts only where nothing solid is behind it, see `EyeTint::Record`.
			bool OverSky = false;
		};

		// Makes the pipelines the first time.
		//
		// @param fragment A shader with two samplers and two uniform blocks, of which the picture
		//                 and `ClearLookUniforms` come first. Red to blue are added up and the
		//                 least of alpha is kept.
		// @param clips    Whether what is nearer than the near plane is left out.
		// @param depth    The depth format of a picture to draw into. The shader then has one sampler
		//                 and gives a share of light, by which what the picture has is multiplied
		//                 wherever nothing solid is nearer.
		// @return Whether there are any.
		bool Ensure(
			RendererAccess::Impl &state,
			const char *fragment,
			bool clips,
			SDL_GPUTextureFormat depth = SDL_GPU_TEXTUREFORMAT_INVALID
		);

		// Draws `things` with vertex uniforms already pushed.
		//
		// @param sheet Whether the sheet a part without a picture wears counts as one. Rays say so;
		//              an eye wants white glass white.
		// @param place Pushes the second block of a thing.
		// @param draws Grows by the draws made.
		void Draw(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			std::span<const Thing> things,
			bool sheet,
			const std::function<void(const Thing &)> &place,
			uint32_t &draws
		) const;

	  private:
		TargetPipeline Plain, Packed;
		TargetFormats Formats = 0;
		bool Tried = false;
	};
}
