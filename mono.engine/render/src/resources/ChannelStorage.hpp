#pragma once

// Device storage for images whose channels repeat.
//
// A one-value image keeps one component on the device, and the sampler's view spreads it back
// over red, green, blue and alpha, so no shader knows. Packing three greys into one RGBA8
// image would cost more: the device has no three-channel format, so that is four bytes for
// three values, where three R8 images cost three.

#include <engine/assets/Texture.hpp>
#include <engine/core/ChannelLayout.hpp>

#include <SDL3/SDL_gpu.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>

namespace engine::render {

	// A device format and how its components reach a sampler.
	struct ChannelStorage {
		SDL_GPUTextureFormat Format = SDL_GPU_TEXTUREFORMAT_INVALID;
		uint32_t BytesPerPixel = 0;
		// Four plain channels when the format stores four.
		core::ChannelLayout Layout;
		// Set instead of `BytesPerPixel` for a format of four by four blocks.
		uint32_t BytesPerBlock = 0;

		// What one level takes on the device.
		uint64_t LevelBytes(uint32_t width, uint32_t height) const {
			if (BytesPerBlock != 0)
				return (uint64_t{width} + 3) / 4 * ((uint64_t{height} + 3) / 4) * BytesPerBlock;
			return uint64_t{width} * height * BytesPerPixel;
		}

		// What the first `levels` levels take together.
		uint64_t ChainBytes(uint32_t width, uint32_t height, uint32_t levels) const {
			uint64_t bytes = 0;
			for (uint32_t level = 0; level < levels; ++level)
				bytes += LevelBytes(assets::MipExtent(width, level), assets::MipExtent(height, level));
			return bytes;
		}

		bool operator==(const ChannelStorage &) const = default;

		// Whether the sampler's view needs no remapping.
		bool Plain() const {
			return Layout == core::ChannelLayout{};
		}

		// The channel that feeds each stored component, two bits each from component zero up.
		// What a shader writing this image selects with.
		uint32_t Selection() const {
			uint32_t packed = 0;
			for (uint32_t component = 0; component < 4; ++component)
				packed |= Layout.Source(component) << (component * 2);
			return packed;
		}
	};

	// How many levels `SDL_GenerateMipmapsForGPUTexture` fills. It halves both sides without
	// stopping at one, so past the level where the short side is one it writes nothing, and a
	// sampler would read what the memory held before.
	inline uint32_t GeneratedLevels(uint32_t width, uint32_t height) {
		return std::max(1u, static_cast<uint32_t>(std::bit_width(std::min(width, height))));
	}

	// The smallest storage for an image of `layout` that would otherwise use `full`.
	//
	// Narrows RGBA8, RGBA16 and RGBA16F to one or two components. There is no one-channel sRGB
	// format, so a grey sRGB image keeps linear 16-bit values, which hold every encoded byte.
	//
	// @param full   A four-component format. Any other format is returned as it is.
	// @param layout What is known about the channels.
	ChannelStorage StoreChannels(SDL_GPUTextureFormat full, const core::ChannelLayout &layout);

	// The channels that repeat in every pixel of every level. Only the eight-bit RGBA formats
	// are read; others answer four plain channels, as does an image no storage could narrow.
	//
	// @param image The image's shape, format and smaller levels.
	// @param base  Its largest level.
	core::ChannelLayout ScanChannels(const assets::TextureData &image, std::span<const std::byte> base);
}
