#pragma once

#include <algorithm>
#include <cstddef>
#include <new>
#include <span>
#include <type_traits>
#include <utility>

// An array of many megabytes that takes more memory without a copy of what it holds.
//
// A `std::vector` that outgrows its memory copies all of it into a larger one, and a table
// of a hundred megabytes takes a whole frame for that. This one keeps addresses for the
// most it may ever hold and takes memory for them as it grows, so what is in it stays
// where it is.
//
// @tier L0 · shared

namespace engine::core {

	// The addresses and the memory below a `GrowingArray`.
	//
	// @since v0.28
	class GrowingMemory {
	  public:
		// Takes no memory yet. Never more than `most` bytes are asked for.
		explicit GrowingMemory(size_t most) : Most(most) {}
		~GrowingMemory();
		GrowingMemory(const GrowingMemory &) = delete;
		GrowingMemory &operator=(const GrowingMemory &) = delete;

		// Makes the first `bytes` writable. What was there stays, and what is new holds
		// anything.
		//
		// Moves only on a system that keeps no addresses for later, such as the web.
		//
		// @throws std::bad_alloc when there is no memory, or for more than the most.
		std::byte *Grow(size_t bytes);

		std::byte *Data() const {
			return First;
		}
		// Bytes that were taken from the system.
		size_t Held() const {
			return Ready;
		}

	  private:
		std::byte *First = nullptr;
		size_t Most = 0;
		size_t Ready = 0;
		// False where `First` came from `malloc`.
		bool Kept = false;
	};

	// Reads and writes as a `std::vector` of plain values, but for `resize`, which leaves
	// new values unset. `clear` keeps the memory, as a vector does.
	//
	// @since v0.28
	template <class T> class GrowingArray {
		static_assert(std::is_trivially_copyable_v<T> && std::is_trivially_destructible_v<T>);

	  public:
		// `most` is how many values it may ever hold. It costs addresses and no memory.
		explicit GrowingArray(size_t most) : Memory(most * sizeof(T)) {}

		T *data() {
			return reinterpret_cast<T *>(Memory.Data());
		}
		const T *data() const {
			return reinterpret_cast<const T *>(Memory.Data());
		}
		size_t size() const {
			return Count;
		}
		bool empty() const {
			return Count == 0;
		}
		T *begin() {
			return data();
		}
		T *end() {
			return data() + Count;
		}
		const T *begin() const {
			return data();
		}
		const T *end() const {
			return data() + Count;
		}
		void resize(size_t count) {
			if (count > Count) (void)Memory.Grow(count * sizeof(T));
			Count = count;
		}
		void clear() {
			Count = 0;
		}
		size_t HeldBytes() const {
			return Memory.Held();
		}

	  private:
		GrowingMemory Memory;
		size_t Count = 0;
	};
}
