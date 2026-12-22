#pragma once

// Copies a content texture by sampling it.
//
// A blit or a copy moves the components a texture stores, and a grey or two-channel image
// stores fewer than it samples as. Anything that copies a named texture draws it instead:
//
//     render::DrawTexture(renderer, command, source, {.Texture = array, .Format = format,
//         .Layer = 3, .Width = 256, .Height = 256});
//
// @tier L12 · client

#include <SDL3/SDL_gpu.h>

#include <cstdint>

namespace engine::render {

	class Renderer;

	// The top left of one layer of a colour target. Pixels outside keep their values.
	struct TextureDrawTarget {
		SDL_GPUTexture *Texture = nullptr;
		SDL_GPUTextureFormat Format = SDL_GPU_TEXTUREFORMAT_INVALID;
		uint32_t Layer = 0;
		uint32_t Width = 0;
		uint32_t Height = 0;
	};

	// Draws the largest level of `source` scaled over `target`, filtered linearly.
	//
	// @return False when the pipeline or the pass is refused, with `SDL_GetError` set.
	bool DrawTexture(Renderer &, SDL_GPUCommandBuffer *, SDL_GPUTexture *source, const TextureDrawTarget &);
}
