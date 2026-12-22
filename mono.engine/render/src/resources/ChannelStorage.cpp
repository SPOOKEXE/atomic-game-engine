#include "resources/ChannelStorage.hpp"

#include <engine/core/Profiling.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>

namespace engine::render {
	namespace {
		static_assert(std::endian::native == std::endian::little, "pixels are read as little-endian words");

		// What every pixel seen so far has in common.
		struct Agreement {
			uint32_t Any = 0;
			uint32_t All = ~0u;
			// Differences between channels one, two and three apart, at the lower one's byte.
			uint32_t OneApart = 0, TwoApart = 0, ThreeApart = 0;

			void Add(std::span<const std::byte> pixels) {
				uint32_t any = Any, all = All, one = OneApart, two = TwoApart, three = ThreeApart;
				for (size_t offset = 0; offset < pixels.size(); offset += 4) {
					uint32_t pixel;
					std::memcpy(&pixel, pixels.data() + offset, 4);
					any |= pixel;
					all &= pixel;
					one |= pixel ^ (pixel >> 8);
					two |= pixel ^ (pixel >> 16);
					three |= pixel ^ (pixel >> 24);
				}
				Any = any, All = all, OneApart = one, TwoApart = two, ThreeApart = three;
			}

			bool Same(size_t low, size_t high) const {
				const uint32_t apart = high - low == 1 ? OneApart : high - low == 2 ? TwoApart : ThreeApart;
				return ((apart >> (low * 8)) & 255u) == 0;
			}

			// @param encoded Colour is sRGB, so an equal alpha byte is another value.
			core::ChannelLayout Layout(bool encoded) const {
				std::array<int, 4> tags{0, 1, 2, 3};
				for (size_t channel = 0; channel < 4; ++channel) {
					const uint32_t any = (Any >> (channel * 8)) & 255u, all = (All >> (channel * 8)) & 255u;
					if (any == 0)
						tags[channel] = core::ChannelLayout::ZERO;
					else if (all == 255)
						tags[channel] = core::ChannelLayout::ONE;
					else if (channel < 3 || !encoded)
						for (size_t earlier = 0; earlier < channel; ++earlier)
							if (Same(earlier, channel)) {
								tags[channel] = tags[earlier];
								break;
							}
				}
				return core::ChannelLayout::FromTags(tags);
			}
		};
	}

	ChannelStorage StoreChannels(SDL_GPUTextureFormat full, const core::ChannelLayout &layout) {
		const uint32_t components = layout.Components();
		const bool one = components <= 1;
		const ChannelStorage plain{full, SDL_GPUTextureFormatTexelBlockSize(full), {}};
		if (components > 2) return plain;
		switch (full) {
		case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM:
			return one ? ChannelStorage{SDL_GPU_TEXTUREFORMAT_R8_UNORM, 1, layout}
					   : ChannelStorage{SDL_GPU_TEXTUREFORMAT_R8G8_UNORM, 2, layout};
		case SDL_GPU_TEXTUREFORMAT_R16G16B16A16_UNORM:
			return one ? ChannelStorage{SDL_GPU_TEXTUREFORMAT_R16_UNORM, 2, layout}
					   : ChannelStorage{SDL_GPU_TEXTUREFORMAT_R16G16_UNORM, 4, layout};
		case SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT:
			return one ? ChannelStorage{SDL_GPU_TEXTUREFORMAT_R16_FLOAT, 2, layout}
					   : ChannelStorage{SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT, 4, layout};
		case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB:
			// Two 16-bit components are no smaller, and alpha is never encoded.
			if (!one || (layout.From[3] >= 0 && layout.Source(0) != 3)) return plain;
			return layout.Source(0) == 3 || components == 0
					   ? ChannelStorage{SDL_GPU_TEXTUREFORMAT_R8_UNORM, 1, layout}
					   : ChannelStorage{SDL_GPU_TEXTUREFORMAT_R16_UNORM, 2, layout};
		default:
			return plain;
		}
	}

	core::ChannelLayout ScanChannels(const assets::TextureData &image, std::span<const std::byte> base) {
		const bool encoded = image.Format == assets::TextureFormat::RGBA8;
		if (!encoded && image.Format != assets::TextureFormat::RGBA8_LINEAR) return {};
		ENGINE_PROFILE_CAT("texture channel scan", core::ProfileCategory::Assets);
		const SDL_GPUTextureFormat full =
			encoded ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
		// Small enough that a colour image is recognised in its first rows.
		constexpr size_t BLOCK = 16 * 1024;
		Agreement agreement;
		core::ChannelLayout layout;
		for (uint32_t level = 0; level < image.LevelCount(); ++level) {
			const std::span<const std::byte> pixels =
				level == 0 ? base : std::span<const std::byte>(image.Mips[level - 1]);
			for (size_t offset = 0; offset < pixels.size(); offset += BLOCK) {
				agreement.Add(pixels.subspan(offset, std::min(BLOCK, pixels.size() - offset)));
				layout = agreement.Layout(encoded);
				if (StoreChannels(full, layout).Format == full) return {};
			}
		}
		return layout;
	}
}
