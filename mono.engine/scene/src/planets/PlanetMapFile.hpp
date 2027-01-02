#pragma once

// The sum a planet's map file ends in, for what makes such files by hand.
//
// @tier L7 · shared

#include <cstddef>
#include <cstdint>
#include <span>

namespace engine::scene::detail {
	// Of whole words, and of what is left of the last one.
	uint64_t PlanetMapSum(std::span<const std::byte> bytes);
}
