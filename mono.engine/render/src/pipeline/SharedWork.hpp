#pragma once

// Pieces of work that background tasks and a frame share: whoever takes a piece first
// does it. So a frame that cannot wait any longer does the pieces nobody has begun, and
// waits only for those that are on a thread already, however long the background queue is.
//
// @tier L12 · client

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace engine::render {
	class SharedWork {
	  public:
		SharedWork() = default;
		explicit SharedWork(size_t pieces)
			: Pieces(pieces), States(std::make_unique<std::atomic<uint8_t>[]>(pieces)) {}

		// @return Whether the piece is the caller's, who then does it and calls `Finish`.
		// @threadsafe
		bool Take(size_t piece) {
			uint8_t free = FREE;
			return States[piece].compare_exchange_strong(free, TAKEN);
		}

		// @threadsafe
		void Finish(size_t piece) {
			States[piece].store(DONE, std::memory_order_release);
			States[piece].notify_all();
		}

		// Blocks until a piece that somebody took is done.
		void Wait(size_t piece) const {
			States[piece].wait(TAKEN, std::memory_order_acquire);
		}

		// Whether every piece from `first` up to `last` is done.
		// @threadsafe
		bool Done(size_t first, size_t last) const {
			for (size_t piece = first; piece < last; ++piece)
				if (States[piece].load(std::memory_order_acquire) != DONE) return false;
			return true;
		}
		bool Done() const {
			return Done(0, Pieces);
		}

		size_t Size() const {
			return Pieces;
		}

	  private:
		enum : uint8_t { FREE, TAKEN, DONE };
		size_t Pieces = 0;
		std::unique_ptr<std::atomic<uint8_t>[]> States;
	};
}
