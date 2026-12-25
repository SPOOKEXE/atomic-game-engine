#pragma once

// How large an image that game content names may be.
//
// One place, because files, network content, script-made images and video frames
// reach the GPU through modules that do not see each other. Render targets,
// shadow maps, character skin bakes and offline image graph bakes are sized by
// the engine or its user and are not held to these numbers.
//
// @tier L0 · shared

#include <cstdint>

namespace engine::core {

	// The most pixels a side of an image handed to a game may have. A decoded
	// image past it is shrunk to fit with its aspect kept, and a baked texture
	// starts at its first mip that fits.
	inline constexpr uint32_t MAXIMUM_GAME_IMAGE_SIDE = 4096;

	// The most pixels a decoder may expand one image to before it is shrunk.
	// Checked against the header, before any pixel allocation, so a small file
	// cannot claim a gigabyte. 8192 x 8192, which is 256 MiB of RGBA8.
	inline constexpr uint64_t MAXIMUM_DECODED_IMAGE_PIXELS = 8192ull * 8192ull;
}
