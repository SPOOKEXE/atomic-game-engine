#pragma once

// What the pieces of a stack of biomes look like, baked once by a compute pass.
//
// Working a blade or a leaf out takes hundreds of steps, and it is the same blade in every frame.
// `scatter-shapes.comp` cuts each piece into layers once and keeps the cuts as pictures. A slice of a
// piece on the screen then looks one of them up.
//
// @tier L12 · client

#include "RendererAccess.hpp"

#include <SDL3/SDL_gpu.h>

#include <array>
#include <cstdint>
#include <unordered_map>

namespace engine::render {
	class ScatterShapes {
	  public:
		// As in engine-noise.glsl.
		static constexpr uint32_t LAYERS = 32, LEVELS = 4, VARIANTS = 2, SLICES = 8;

		struct Ask {
			// The name of the stack's text and its texels.
			uint32_t Text = 0;
			SDL_GPUTexture *Texels = nullptr;
			uint32_t Pieces = 0;
			// How tall the coat is where a length of 1 is a metre.
			float Height = 0.25f;
			// The sheet of leaves and petals, or null, and which state of it.
			SDL_GPUTexture *Pictures = nullptr;
			uint64_t PictureRevision = 0;
		};

		// Shape, then colour and light.
		using Sheets = std::array<SDL_GPUTexture *, 2>;

		// The pictures of a stack, or null while they are baked: one piece a frame. May be called
		// while a pass is recorded, as it submits commands of its own.
		const Sheets *Find(RendererAccess::Impl &state, const Ask &ask);

		void Release(SDL_GPUDevice *device);

	  private:
		struct Entry {
			Sheets Pictures{};
			uint32_t Tile = 0, Baked = 0;
			uint64_t Asked = 0, Used = 0;
			bool Refused = false;
		};

		bool Make(SDL_GPUDevice *device, const Ask &ask, Entry &entry);
		bool Bake(RendererAccess::Impl &state, const Ask &ask, const Entry &entry);
		static void Drop(SDL_GPUDevice *device, Entry &entry);
		void Trim(RendererAccess::Impl &state);

		std::unordered_map<uint64_t, Entry> Entries;
		SDL_GPUComputePipeline *Pipeline = nullptr;
		uint64_t Trimmed = 0;
	};
}
