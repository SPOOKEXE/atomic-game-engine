#pragma once

// Reads block compressed textures back into pixels.
//
// A GPU samples these formats itself. This is for the places that need pixels: a
// device that lacks the format, a script reading an image, a thumbnail and the
// tests of the encoder.
//
// It reads the block kinds `bake` writes: BC1 with four colours, BC4, BC7 mode 6
// and ASTC 4x4 with one partition, a full weight grid and direct endpoints. A
// file from another encoder may use the rest of BC7 and ASTC, and is refused.
//
// @tier L8 · shared

#include <engine/assets/Texture.hpp>

#include <cstddef>
#include <cstdint>
#include <span>

namespace engine::assets {

	// The pixel format a block format decodes to: `R8` for one channel, and
	// four channels with or without sRGB for the rest. A pixel format answers
	// itself.
	constexpr TextureFormat DecodedFormat(TextureFormat format) {
		if (BytesPerBlock(format) == 0) return format;
		if (format == TextureFormat::BC4_UNORM) return TextureFormat::R8;
		return IsSRGB(format) ? TextureFormat::RGBA8 : TextureFormat::RGBA8_LINEAR;
	}

	// Decodes one level.
	//
	// @param format The block format.
	// @param blocks Exactly `LevelBytes(format, width, height)` bytes.
	// @param pixels Exactly the decoded level's bytes.
	// @return `false` when a size is wrong, the format has no blocks or a block
	//         is a kind this does not read. `pixels` may be partly written.
	bool DecodeLevel(
		TextureFormat format,
		uint32_t width,
		uint32_t height,
		std::span<const std::byte> blocks,
		std::span<std::byte> pixels
	);

	// Decodes a whole texture, chain and flipbook layout included. A texture that
	// already holds pixels is copied.
	//
	// @return `false` for a texture that is not valid or a block this does not
	//         read. `out` is then untouched.
	bool DecodeBlocks(const TextureData &source, TextureData &out);
}
