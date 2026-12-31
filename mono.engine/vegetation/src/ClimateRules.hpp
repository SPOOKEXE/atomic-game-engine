#pragma once

// How the lie of the ground changes its climate, on flat worlds and on round bodies.

#include <algorithm>

namespace engine::vegetation {
	// Metres above the water over which the ground dries out.
	inline constexpr float SHORE = 5.0f;
	// What the deepest gully gains over an even slope and the sharpest rib lacks.
	inline constexpr float GATHERED_WATER = 0.15f;
	inline constexpr float GATHERED_SOIL = 0.4f;
	// Degrees and share of the moisture that a slope square to the noon sun gains and loses.
	inline constexpr float SUN_WARMS = 5.0f;
	inline constexpr float SUN_DRIES = 0.14f;
	// What a slope of 60 degrees and more loses.
	inline constexpr float STEEP_DRIES = 0.2f;
	inline constexpr float STEEP_BARES = 0.35f;

	// How damp the soil is some metres over the water that it draws from.
	//
	// @param moisture Of the land around.
	inline float MoistureBy(float overWater, float moisture) {
		const float shore = std::clamp(1.0f - overWater * (1.0f / SHORE), 0.0f, 1.0f);
		return std::clamp(moisture + (1.0f - moisture) * shore * shore, 0.0f, 1.0f);
	}
}
