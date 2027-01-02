#pragma once

// Changes the pace of an imported flipbook.
//
// @tier L9 · shared

#include <engine/assets/Texture.hpp>

#include <string>

namespace engine::bake {

	// Plays a flipbook at `rate` frames a second. Frames of unequal length keep
	// their proportions, and an image without frames is left alone.
	//
	// @param rate    Finite and above zero.
	// @param texture Left alone on failure.
	bool RetimeFlipbook(assets::TextureData &texture, float rate, std::string &failure);

	// Marks an ordinary image as a square grid of frames.
	//
	// @param side   Cells along each side: 1, 2, 4, 8 or 16.
	// @param frames How many of them hold a frame.
	bool MarkFlipbook(
		assets::TextureData &texture, uint8_t side, uint16_t frames, float rate, std::string &failure
	);
}
