#pragma once

// How the lie of the ground changes its climate, on flat worlds and on round bodies.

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
}
