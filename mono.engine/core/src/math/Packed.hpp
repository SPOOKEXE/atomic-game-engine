#pragma once

// Typed access to packed byte streams, shared by the buffer kernels here.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <vector>

namespace engine::core::math {

	using Bytes = std::span<std::byte>;
	using ConstBytes = std::span<const std::byte>;

	// `a * b`, or the largest number when that does not fit. A script supplies
	// the counts and strides, so a size must never wrap into one that looks
	// small enough.
	constexpr uint64_t Product(uint64_t a, uint64_t b) {
		return b != 0 && a > UINT64_MAX / b ? UINT64_MAX : a * b;
	}

	// Bytes `elements` 4-byte words need.
	constexpr uint64_t Words(uint64_t elements) {
		return Product(elements, 4);
	}

	inline bool Fits(size_t length, uint64_t needed) {
		return static_cast<uint64_t>(length) >= needed;
	}

	// Whether `count` records `stride` apart, the last `width` wide, fit in
	// `length` bytes from `offset`.
	inline bool RecordsFit(size_t length, uint64_t offset, uint64_t count, uint64_t stride, uint64_t width) {
		if (count == 0) return true;
		return offset <= length && width <= length - offset &&
			   Product(count - 1, stride) <= length - offset - width;
	}

	// `input`, or a copy of it in `copy` when it shares bytes with `out`. For a
	// stream of indices or offsets a kernel checks first and reads again once it
	// is writing: a script may hand over one buffer as both, and its own output
	// must not change an index that has passed the check.
	inline ConstBytes Unshared(ConstBytes input, ConstBytes out, std::vector<std::byte> &copy) {
		if (input.data() >= out.data() + out.size() || out.data() >= input.data() + input.size())
			return input;
		copy.assign(input.begin(), input.end());
		return copy;
	}

	// The most entries one call files in a hash of cubes, and the most cubes it
	// looks up. A script picks the cube size, so a box a million cubes wide is
	// one float away; past these the call refuses.
	constexpr double MAX_CUBE_ENTRIES = 2097152.0;
	constexpr double MAX_CUBE_LOOKUPS = 67108864.0;

	// How many cubes of `cell` the box from `low` to `high` touches; infinity
	// for one that is not finite or lies past what a cube's index holds.
	inline double CubesTouched(const double (&low)[3], const double (&high)[3], double cell) {
		double count = 1.0;
		for (int k = 0; k < 3; ++k) {
			const double from = std::floor(low[k] / cell), to = std::floor(high[k] / cell);
			constexpr double MOST = 1099511627776.0; // 2^40, so a cube's key cannot wrap
			if (!(from >= -MOST && to <= MOST)) return std::numeric_limits<double>::infinity();
			count *= std::max(to - from + 1.0, 0.0);
		}
		return count;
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
