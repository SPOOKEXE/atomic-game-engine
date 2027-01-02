#include "Decoders.hpp"

#include <engine/bake/Image.hpp>
#include <engine/bake/Importer.hpp>

#include <cstdint>
#include <string>

namespace engine::bake {

	bool ReadImage(std::span<const std::byte> bytes, assets::TextureData &out, std::string &failure) {
		const Importer *row = ImporterRegistry::BuiltIn().For({}, bytes);
		if (row == nullptr || !row->Image) {
			failure = "image: not a format this reads";
			return false;
		}
		ImportNote refused;
		if (row->Image(bytes, out, refused)) return true;
		failure = Text(refused);
		return false;
	}

	bool RasterizeSvg(
		std::span<const std::byte> bytes,
		uint32_t width,
		uint32_t height,
		assets::TextureData &out,
		std::string &failure
	) {
		// **The caller's target is checked here and the document's own size is
		// checked in `Svg.cpp`.** They are different numbers from different
		// people: this one is a pipeline's, and the reason it is refused rather
		// than clamped is `assets::ResizeImage`'s - a texture silently smaller
		// than what was asked for is a bake that looks like it worked.
		if ((width == 0) != (height == 0)) {
			failure = "svg: a raster target of " + std::to_string(width) + "x" + std::to_string(height) +
					  " - give both axes, or neither for the size the document declares";
			return false;
		}
		if (width > assets::Texture::MAXIMUM_DIMENSION || height > assets::Texture::MAXIMUM_DIMENSION) {
			failure = "svg: a raster target past " + std::to_string(assets::Texture::MAXIMUM_DIMENSION) +
					  " pixels on an axis";
			return false;
		}
		return ReadSvg(bytes, width, height, out, failure);
	}
}
