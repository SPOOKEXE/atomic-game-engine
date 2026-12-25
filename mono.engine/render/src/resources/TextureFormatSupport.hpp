#pragma once

#include "resources/ChannelStorage.hpp"

#include <engine/assets/Texture.hpp>

#include <SDL3/SDL_gpu.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>

namespace engine::render::detail {
	// Where an asset format's pixels go on the device. `layout` narrows the eight-bit and
	// half-float RGBA formats; `R8` is one component spread to grey whatever it says.
	inline std::optional<ChannelStorage>
	TextureStorageFor(assets::TextureFormat format, const core::ChannelLayout &layout = {}) {
		switch (format) {
		case assets::TextureFormat::RGBA8:
			return StoreChannels(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB, layout);
		case assets::TextureFormat::RGBA8_LINEAR:
			return StoreChannels(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, layout);
		case assets::TextureFormat::R8:
			return ChannelStorage{SDL_GPU_TEXTUREFORMAT_R8_UNORM, 1, core::ChannelLayout::Grey()};
		case assets::TextureFormat::RGBA4_UNORM:
			return ChannelStorage{SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, 4, {}};
		case assets::TextureFormat::RGBA4_SRGB:
			return ChannelStorage{SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB, 4, {}};
		case assets::TextureFormat::RGBA16_FLOAT:
			return StoreChannels(SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, layout);
		case assets::TextureFormat::RGBA32_FLOAT:
			return ChannelStorage{SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT, 16, {}};
		case assets::TextureFormat::R16_FLOAT:
			return ChannelStorage{SDL_GPU_TEXTUREFORMAT_R16_FLOAT, 2, {}};
		case assets::TextureFormat::R32_FLOAT:
			return ChannelStorage{SDL_GPU_TEXTUREFORMAT_R32_FLOAT, 4, {}};
		case assets::TextureFormat::BC1_SRGB:
			return ChannelStorage{SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM_SRGB, 0, {}, 8};
		case assets::TextureFormat::BC1_UNORM:
			return ChannelStorage{SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM, 0, {}, 8};
		case assets::TextureFormat::BC4_UNORM:
			return ChannelStorage{SDL_GPU_TEXTUREFORMAT_BC4_R_UNORM, 0, core::ChannelLayout::Grey(), 8};
		case assets::TextureFormat::BC7_SRGB:
			return ChannelStorage{SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM_SRGB, 0, {}, 16};
		case assets::TextureFormat::BC7_UNORM:
			return ChannelStorage{SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM, 0, {}, 16};
		case assets::TextureFormat::ASTC4X4_SRGB:
			return ChannelStorage{SDL_GPU_TEXTUREFORMAT_ASTC_4x4_UNORM_SRGB, 0, {}, 16};
		case assets::TextureFormat::ASTC4X4_UNORM:
			return ChannelStorage{SDL_GPU_TEXTUREFORMAT_ASTC_4x4_UNORM, 0, {}, 16};
		}
		return std::nullopt;
	}

	inline bool SupportsTextureFormat(SDL_GPUDevice *device, assets::TextureFormat format) {
		const auto storage = TextureStorageFor(format);
		return device != nullptr && storage.has_value() &&
			   SDL_GPUTextureSupportsFormat(
				   device, storage->Format, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_SAMPLER
			   );
	}

	// `TextureStorageFor`, or four channels where the device cannot sample the narrow format:
	// one 16-bit component is optional in Vulkan.
	inline std::optional<ChannelStorage>
	DeviceStorageFor(SDL_GPUDevice *device, assets::TextureFormat format, const core::ChannelLayout &layout) {
		const auto storage = TextureStorageFor(format, layout);
		if (!storage || storage->Plain() ||
			SDL_GPUTextureSupportsFormat(
				device, storage->Format, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_SAMPLER
			))
			return storage;
		return TextureStorageFor(format);
	}

	// How many levels a picture made while the engine runs gets: all that the device can fill
	// from the first one, or that one alone where it cannot draw into the format.
	inline uint32_t
	FilledLevels(SDL_GPUDevice *device, const ChannelStorage &storage, uint32_t width, uint32_t height) {
		if (storage.BytesPerBlock != 0 || !SDL_GPUTextureSupportsFormat(
											  device,
											  storage.Format,
											  SDL_GPU_TEXTURETYPE_2D,
											  SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET
										  ))
			return 1;
		return GeneratedLevels(width, height);
	}

	// Linear 16-bit value of each sRGB byte.
	inline const std::array<uint16_t, 256> &LinearFromEncoded() {
		static const auto table = [] {
			std::array<uint16_t, 256> values{};
			for (size_t byte = 0; byte < values.size(); ++byte) {
				const double encoded = static_cast<double>(byte) / 255.0;
				const double linear =
					encoded <= 0.04045 ? encoded / 12.92 : std::pow((encoded + 0.055) / 1.055, 2.4);
				values[byte] = static_cast<uint16_t>(std::lround(linear * 65535.0));
			}
			return values;
		}();
		return table;
	}

	// Converts source pixels into the bytes `storage` keeps on the device.
	//
	// @return False for a partial pixel or a destination of another size.
	inline bool CopyPixelsForUpload(
		assets::TextureFormat format,
		const ChannelStorage &storage,
		std::span<const std::byte> source,
		std::span<std::byte> destination
	) {
		// Blocks go to the device as they are.
		if (storage.BytesPerBlock != 0) {
			if (assets::BytesPerBlock(format) != storage.BytesPerBlock ||
				source.size() != destination.size() || source.size() % storage.BytesPerBlock != 0)
				return false;
			if (!source.empty()) std::memcpy(destination.data(), source.data(), source.size());
			return true;
		}
		const uint32_t sourceBytes = assets::BytesPerPixel(format);
		const uint32_t storedBytes = storage.BytesPerPixel;
		const size_t pixels = sourceBytes == 0 ? 0 : source.size() / sourceBytes;
		if (sourceBytes == 0 || storedBytes == 0 || source.size() % sourceBytes != 0 ||
			pixels > std::numeric_limits<size_t>::max() / storedBytes ||
			destination.size() != pixels * storedBytes)
			return false;
		if (source.empty()) return true;
		if (format == assets::TextureFormat::RGBA4_UNORM || format == assets::TextureFormat::RGBA4_SRGB) {
			for (size_t pixel = 0; pixel < pixels; pixel++) {
				const uint16_t packed = std::to_integer<uint8_t>(source[pixel * 2]) |
										(uint16_t(std::to_integer<uint8_t>(source[pixel * 2 + 1])) << 8);
				for (uint32_t channel = 0; channel < 4; channel++) {
					const uint8_t nibble = static_cast<uint8_t>((packed >> (channel * 4)) & 15u);
					destination[pixel * 4 + channel] = std::byte{static_cast<uint8_t>(nibble * 17u)};
				}
			}
			return true;
		}
		if (sourceBytes == storedBytes) {
			std::memcpy(destination.data(), source.data(), source.size());
			return true;
		}
		// A narrowed RGBA image keeps the channel behind each stored component.
		const uint32_t components = storage.Layout.Components() > 1 ? 2 : 1;
		if (storage.Format == SDL_GPU_TEXTUREFORMAT_R16_UNORM) {
			const auto &linear = LinearFromEncoded();
			const size_t channel = storage.Layout.Source(0);
			for (size_t pixel = 0; pixel < pixels; pixel++)
				std::memcpy(
					&destination[pixel * 2], &linear[std::to_integer<uint8_t>(source[pixel * 4 + channel])], 2
				);
			return true;
		}
		const size_t width = storedBytes / components;
		if (width != sourceBytes / 4) return false;
		for (uint32_t component = 0; component < components; component++) {
			const size_t from = storage.Layout.Source(component) * width, to = component * width;
			if (width == 1)
				for (size_t pixel = 0; pixel < pixels; pixel++)
					destination[pixel * storedBytes + to] = source[pixel * 4 + from];
			else
				for (size_t pixel = 0; pixel < pixels; pixel++)
					std::memcpy(&destination[pixel * storedBytes + to], &source[pixel * 8 + from], 2);
		}
		return true;
	}

}
