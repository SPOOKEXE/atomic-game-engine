#pragma once

// Compresses textures into the blocks a GPU samples.
//
// The encoders pick one good endpoint pair a block and refine it, which is the
// quality of a fast preset and not of an exhaustive search. Nothing but the
// pixels reaches the bytes.
//
// @tier L9 · shared

#include <engine/assets/Texture.hpp>

#include <cstdint>
#include <string_view>

namespace engine::bake {

	// Which family of blocks a device samples.
	enum class BlockFamily : uint8_t {
		// Desktop and VR.
		Bc,
		// Phones.
		Astc,
	};

	// The block format `image` should take: one channel, opaque colour, or colour
	// with alpha. Answers the image's own format when it has none, which is any
	// float or already compressed image and one whose sides are not multiples of
	// four. Direct3D refuses those.
	assets::TextureFormat BlockFormatFor(const assets::TextureData &image, BlockFamily family);

	// Compresses every level of an image.
	//
	// @param image  Eight bits a channel.
	// @param format A block format, normally from `BlockFormatFor`.
	// @param out    Filled on success, left alone on failure.
	// @return `false` for an invalid image or a pair of formats that hold
	//         different things.
	bool
	EncodeBlocks(const assets::TextureData &image, assets::TextureFormat format, assets::TextureData &out);
}
