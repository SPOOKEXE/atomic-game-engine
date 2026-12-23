#pragma once

// Image import to `assets::TextureData`. Format detection uses bytes, and input
// lengths are checked before allocation.
// @tier L9 · shared

#include <engine/assets/Texture.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace engine::bake {

	// Decodes an image into RGBA8 texture data.
	//
	// The built-in row of `Importer.hpp` whose signature the bytes carry does the
	// work. An SVG has no signature and no size, so it is refused here, and
	// `RasterizeSvg` is the entry that takes one.
	//
	// @param bytes   The file.
	// @param out     Filled on success, left alone on failure.
	// @param failure Set to why on failure, so a bake tool can name the file
	//                *and* the reason. Untouched on success.
	// @return `false` on anything this cannot read or will not trust.
	bool ReadImage(std::span<const std::byte> bytes, assets::TextureData &out, std::string &failure);

	// Rasterises an SVG into RGBA8 at a size.
	//
	// **A vector drawing has no pixels, so the target is a parameter and not a
	// resize afterwards.** Rasterising at the size wanted and rasterising large
	// then box-filtering down are different pictures: the second samples a
	// drawing that was never that sharp, and the edges it produces are the
	// resampler's rather than the shape's.
	//
	// The subset is small and everything outside it is refused by name - see
	// `bake/src/Svg.cpp`. The document's own counts are
	// all bounded before they are used, and a DOCTYPE or entity declaration is
	// refused outright.
	//
	// @param bytes   The document.
	// @param width   The target width in pixels. Zero, with a zero `height`,
	//                means the size the document declares - which is the only
	//                size it can be said to have.
	// @param height  The target height, under the same rule.
	// @param out     Filled on success, left alone on failure.
	// @param failure Set to why on failure, naming what was refused.
	// @return `false` for a malformed document, an unsupported feature, or a
	//         target that is zero, mixed with a zero, or past
	//         `assets::Texture::MAXIMUM_DIMENSION`.
	// @since v0.14
	bool RasterizeSvg(
		std::span<const std::byte> bytes,
		uint32_t width,
		uint32_t height,
		assets::TextureData &out,
		std::string &failure
	);

}
