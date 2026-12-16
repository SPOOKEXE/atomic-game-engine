#pragma once

// Values a packed snapshot cannot shrink, for the cases that need a join to
// cross in several chunks.

#include <engine/core/Random.hpp>

#include <cstddef>
#include <cstdint>
#include <string>

namespace replication_test {
	// A number in [0, 1) that `index` fixes.
	inline float Noise(int index) {
		return engine::core::Random::Float(static_cast<uint32_t>(index), 1);
	}

	// `size` bytes whose first is `first`.
	inline std::string NoisyText(size_t size, char first) {
		std::string text(size, first);
		for (size_t index = 1; index < size; index++)
			text[index] = static_cast<char>(engine::core::Random::Bits(static_cast<uint32_t>(index), 2));
		return text;
	}
}
