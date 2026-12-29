#pragma once

// What the pieces of a stack of biomes look like, baked once by a compute pass.
//
// Working a blade or a leaf out takes hundreds of steps, and it is the same blade in every frame.
// `scatter-shapes.comp` cuts each piece into layers once and keeps the cuts as pictures. A slice of a
// piece on the screen then looks one of them up. They are kept by what the piece looks like, so all
// stacks that have a piece share them.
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
		// So many pieces are baked in one frame at most, however many new ones come into view.
		static constexpr uint32_t MOST_BAKES = 16;

		// One piece of a stack.
		struct Ask {
			// What it looks like, `ScatterStack::Look`: pieces of any stack share by it.
			uint64_t Look = 0;
			uint32_t Piece = 0;
			bool Tuft = false;
			// The texels of the stack.
			SDL_GPUTexture *Texels = nullptr;
			// How tall the coat is where a length of 1 is a metre, and the piece's share of it.
			float Height = 0.25f, Tall = 1.0f;
			// The sheet of leaves and petals when the piece wears one of them, and which state of it.
			SDL_GPUTexture *Pictures = nullptr;
			uint64_t PictureRevision = 0;
			// How wide the nearest one is in the picture.
			float Pixels = 0.0f;
		};

		// Shape, then colour and light.
		using Sheets = std::array<SDL_GPUTexture *, 2>;

		// The pictures of a piece, or null until they are baked. They have as many texels as the picture
		// shows, and are baked again when it shows more, or for long much less. May be called while a pass
		// is recorded, as it submits commands of its own.
		const Sheets *Find(RendererAccess::Impl &state, const Ask &ask);

		void Release(SDL_GPUDevice *device);

	  private:
		struct Entry {
			Sheets Pictures{};
			uint32_t Tile = 0;
			// The frames it was first asked for, last used, and last needed all its texels.
			uint64_t Asked = 0, Used = 0, Needed = 0;
			uint64_t Bytes = 0;
			bool Baked = false, Refused = false;
		};

		bool Make(SDL_GPUDevice *device, const Ask &ask, Entry &entry);
		bool Bake(RendererAccess::Impl &state, const Ask &ask, const Entry &entry);
		void Drop(SDL_GPUDevice *device, Entry &entry);
		void Trim(RendererAccess::Impl &state);

		std::unordered_map<uint64_t, Entry> Entries;
		SDL_GPUComputePipeline *Pipeline = nullptr;
		uint64_t Trimmed = 0;
		// What all sheets take on the device.
		uint64_t Held = 0;
		uint64_t BakeFrame = 0;
		uint32_t Bakes = 0;
	};
}
