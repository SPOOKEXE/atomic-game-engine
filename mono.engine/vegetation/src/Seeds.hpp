#pragma once

// Hashes, the per-plant random stream, and the curve every rule fades by.
//
// Everything a plant draws comes from its own 64-bit seed and a counter, so a
// plant does not depend on which worker grew it, or on which plants were grown
// before it.

#include <engine/core/math/Noise.hpp>

#include <algorithm>
#include <cstdint>
#include <string_view>

namespace engine::vegetation {

	// Folds `value` into a running hash.
	inline uint64_t Combine(uint64_t hash, uint64_t value) {
		return core::math::noise::Mix(hash ^ core::math::noise::Mix(value));
	}

	// A hash of text by its bytes, so a species keeps its patches in every process.
	inline uint64_t HashText(std::string_view text) {
		uint64_t hash = 0xcbf29ce484222325ull;
		for (const char c : text)
			hash = (hash ^ static_cast<uint8_t>(c)) * 0x100000001b3ull;
		return core::math::noise::Mix(hash);
	}

	// The top 24 bits of a hash as a float in `[0, 1)`, exact on every machine.
	inline float UnitFloat(uint64_t hash) {
		return static_cast<float>(hash >> 40) * (1.0f / 16777216.0f);
	}

	// 0 below `low`, 1 above `high`, smooth between.
	inline float Ramp(float low, float high, float value) {
		const float t = std::clamp((value - low) / (high - low), 0.0f, 1.0f);
		return t * t * (3.0f - 2.0f * t);
	}

	// Draws in order from one seed.
	class Stream {
	  public:
		explicit Stream(uint64_t seed) : Seed(seed) {}

		// A float in `[0, 1)`.
		float Unit() {
			return UnitFloat(core::math::noise::Mix(Seed + 0x9e3779b97f4a7c15ull * ++Count));
		}
		// A float in `[-1, 1)`.
		float Signed() {
			return Unit() * 2.0f - 1.0f;
		}
		// A float in `[minimum, maximum)`.
		float Range(float minimum, float maximum) {
			return minimum + (maximum - minimum) * Unit();
		}
		// An independent stream for part `index` of this one, so adding a draw to
		// one part of a plant leaves the others as they were.
		Stream Fork(uint64_t index) const {
			return Stream(Combine(Seed, index));
		}

	  private:
		uint64_t Seed;
		uint64_t Count = 0;
	};
}
