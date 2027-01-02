#pragma once

// Upload buffers waiting to be used again.
//
// SDL gives every transfer buffer device memory of its own, so one made for a
// single upload costs the driver an allocation and a free: 0.6 ms together on
// an RTX card, whatever its size. Most uploads outside the frame's own streams
// are of that kind: a texture, some glyphs, a mesh. A buffer set aside here goes
// to the next that asks for no more than it holds.
//
// The pool only keeps count. Whoever owns the device releases what it hands
// back; see `gpu::CreateTransferBuffer`.
//
// @tier L12 · client

#include <SDL3/SDL_gpu.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace engine::render {
	class StagingPool {
	  public:
		// The largest buffer it keeps, and what it holds at most. Larger uploads are loads,
		// where the copy itself takes longer than the allocation.
		//@{
		static constexpr uint32_t MOST_EACH = 4u << 20;
		static constexpr uint64_t MOST_BYTES = uint64_t(32) << 20;
		//@}
		// Long enough for a picture that is edited now and then.
		static constexpr uint64_t MOST_FRAMES = 600;
		// The card may still read one set aside a few frames ago, and SDL would make
		// another behind it.
		static constexpr uint64_t QUIET_FRAMES = 4;

		struct Buffer {
			SDL_GPUTransferBuffer *Handle = nullptr;
			uint32_t Capacity = 0;
		};

		// The smallest that holds `size` bytes, now the caller's, or none. Never one of
		// more than twice what was asked for, or 64 KB: the caller may keep it for good.
		Buffer Take(uint32_t size);

		// Sets `buffer` aside. `drop` gets those to release for it, the oldest first, and
		// the buffer itself if it is too large to keep.
		void Park(const Buffer &buffer, std::vector<SDL_GPUTransferBuffer *> &drop);

		// Begins another frame, which is any batch of commands. `drop` gets what nobody asked for in time.
		void NextFrame(std::vector<SDL_GPUTransferBuffer *> &drop);

		// Empties it into `drop`.
		void Clear(std::vector<SDL_GPUTransferBuffer *> &drop);

		uint64_t Bytes() const {
			return Held;
		}
		size_t Count() const {
			return Parked.size();
		}

	  private:
		struct Entry {
			Buffer Kept;
			uint64_t Frame = 0;
		};
		// The oldest first.
		std::vector<Entry> Parked;
		uint64_t Held = 0;
		uint64_t Frame = 0;

		void DropOldest(size_t count, std::vector<SDL_GPUTransferBuffer *> &drop);
	};
}
