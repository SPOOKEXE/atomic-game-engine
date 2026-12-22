#pragma once

// Typed access to packed byte streams, shared by the buffer kernels here.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace engine::core::math {

	using Bytes = std::span<std::byte>;
	using ConstBytes = std::span<const std::byte>;

	// Bytes `elements` 4-byte words need, in 64 bits so no product wraps.
	constexpr uint64_t Words(uint64_t elements) {
		return elements * 4;
	}

	inline bool Fits(size_t length, uint64_t needed) {
		return static_cast<uint64_t>(length) >= needed;
	}

	// A typed view of a stream. Aligned streams (every Luau `buffer` and
	// `ArrayBuffer`) are read in place; an unaligned one is copied into
	// `scratch` first. Element loops then index a plain pointer, which is
	// what keeps the kernels fast in the `-O0` dev build.
	template <typename T> const T *View(ConstBytes bytes, size_t elements, std::vector<T> &scratch) {
		if (reinterpret_cast<uintptr_t>(bytes.data()) % alignof(T) == 0) {
			return reinterpret_cast<const T *>(bytes.data());
		}
		scratch.resize(elements);
		std::memcpy(scratch.data(), bytes.data(), elements * sizeof(T));
		return scratch.data();
	}

	// A writable typed view of `out`. `Commit` copies an unaligned stream's
	// scratch back; an aligned one was written in place.
	template <typename T> struct Output {
		Bytes Target;
		std::vector<T> Scratch;
		T *Data = nullptr;

		Output(Bytes target, size_t elements, bool keep) : Target(target) {
			if (reinterpret_cast<uintptr_t>(target.data()) % alignof(T) == 0) {
				Data = reinterpret_cast<T *>(target.data());
				return;
			}
			Scratch.resize(elements);
			if (keep) std::memcpy(Scratch.data(), target.data(), elements * sizeof(T));
			Data = Scratch.data();
		}

		void Commit() {
			if (!Scratch.empty()) std::memcpy(Target.data(), Scratch.data(), Scratch.size() * sizeof(T));
		}
	};
}
