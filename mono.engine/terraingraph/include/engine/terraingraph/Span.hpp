#pragma once

// Ranges of numbers and of places.
//
// @tier L6 · shared

#include <cstddef>

namespace engine::terraingraph {
	// The most places that one step works on at once: a few kilobytes a row, which stay in the
	// nearest cache.
	inline constexpr size_t BLOCK_PLACES = 128;
	// Metres from the world's zero past which every place is taken as this one.
	inline constexpr double FARTHEST = 1.0e9;
	// No ground is higher or deeper, in metres.
	inline constexpr double HIGHEST = 100'000.0;

	// Every number from `Low` to `High`, both included.
	struct Span {
		double Low = 0.0, High = 0.0;

		double Wide() const {
			return High - Low;
		}
		bool Holds(double value) const {
			return value >= Low && value <= High;
		}
		bool operator==(const Span &) const = default;
	};

	// A box of places, in metres from the world's zero. By itself it is the whole world.
	struct Area {
		Span X{-FARTHEST, FARTHEST}, Z{-FARTHEST, FARTHEST};
		// Read by outputs in space alone.
		Span Y{-FARTHEST, FARTHEST};
	};
}
