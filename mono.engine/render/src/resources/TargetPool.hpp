#pragma once

// Render targets waiting to be used again.
//
// Images sized by a view come and go together: two viewports of different
// sizes drawn in turn ask for each other's sizes, and one that is resized and
// put back asks for what it just gave up. A target set aside here goes to the
// next that asks for the very same shape. It holds a fixed number of bytes at
// most and keeps nothing for longer than `MOST_FRAMES`.
//
// The pool only keeps count. Whoever owns the device releases what it hands
// back; see `gpu::TakeTarget`.
//
// @tier L12 · client

#include <SDL3/SDL_gpu.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace engine::render {
	// All that two targets have to agree on to stand in for each other.
	struct TargetShape {
		SDL_GPUTextureType Type = SDL_GPU_TEXTURETYPE_2D;
		SDL_GPUTextureFormat Format = SDL_GPU_TEXTUREFORMAT_INVALID;
		SDL_GPUTextureUsageFlags Usage = 0;
		uint32_t Width = 0;
		uint32_t Height = 0;
		uint32_t Layers = 0;
		uint32_t Levels = 0;
		SDL_GPUSampleCount Samples = SDL_GPU_SAMPLECOUNT_1;

		bool operator==(const TargetShape &) const = default;
		// False for a texture with properties of its own, which no shape states.
		bool IsValid() const {
			return Width > 0 && Height > 0;
		}
	};

	TargetShape ShapeOf(const SDL_GPUTextureCreateInfo &info);

	class TargetPool {
	  public:
		// What it holds at most: about two sets of images for a view of two
		// million pixels.
		static constexpr uint64_t MOST_BYTES = uint64_t(192) << 20;
		// Long enough for some viewports drawn in turn, short enough that a
		// closed one's memory is soon back.
		static constexpr uint64_t MOST_FRAMES = 90;

		// A target of exactly this shape, now the caller's, or null. Never one set
		// aside in this same frame, as what was recorded may still name it.
		SDL_GPUTexture *Take(const TargetShape &shape);

		// Sets `texture` aside. `drop` gets those to release for it, the oldest
		// first, and the texture itself if it is larger than the whole pool.
		void Park(
			SDL_GPUTexture *texture,
			const TargetShape &shape,
			uint64_t bytes,
			std::vector<SDL_GPUTexture *> &drop
		);

		// Begins another frame, which is any batch of commands. `drop` gets what nobody asked for in time.
		void NextFrame(std::vector<SDL_GPUTexture *> &drop);

		// Empties it into `drop`.
		void Clear(std::vector<SDL_GPUTexture *> &drop);

		uint64_t Bytes() const {
			return Held;
		}
		size_t Count() const {
			return Parked.size();
		}

	  private:
		struct Entry {
			SDL_GPUTexture *Texture = nullptr;
			TargetShape Shape;
			uint64_t Bytes = 0;
			uint64_t Frame = 0;
		};
		// The oldest first.
		std::vector<Entry> Parked;
		uint64_t Held = 0;
		uint64_t Frame = 0;

		void DropOldest(size_t count, std::vector<SDL_GPUTexture *> &drop);
	};
}
