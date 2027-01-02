#include "Decoders.hpp"

#include <engine/core/ImageLimits.hpp>
#include <engine/imagecodec/Image.hpp>

namespace engine::bake {
	namespace {
		bool DecodeShared(
			std::span<const std::byte> bytes,
			imagecodec::Format format,
			assets::TextureData &out,
			std::string &failure
		) {
			// Studio previews a game's own source images through here, so the header
			// is held to the shared decode ceiling as well as to the side limit.
			const imagecodec::Limits limits{
				assets::Texture::MAXIMUM_DIMENSION,
				assets::Texture::MAXIMUM_DIMENSION,
				128 * 1024 * 1024,
				static_cast<size_t>(core::MAXIMUM_DECODED_IMAGE_PIXELS) * 4
			};
			imagecodec::Image decoded;
			if (!imagecodec::Decode(bytes, format, decoded, failure, limits)) return false;
			assets::TextureData texture;
			texture.Width = decoded.Width;
			texture.Height = decoded.Height;
			texture.Format = assets::TextureFormat::RGBA8;
			texture.Pixels = std::move(decoded.Pixels);
			out = std::move(texture);
			return true;
		}
	}
	bool ReadPng(std::span<const std::byte> bytes, assets::TextureData &out, std::string &failure) {
		return DecodeShared(bytes, imagecodec::Format::Png, out, failure);
	}
	bool ReadJpeg(std::span<const std::byte> bytes, assets::TextureData &out, std::string &failure) {
		return DecodeShared(bytes, imagecodec::Format::Jpeg, out, failure);
	}
}
