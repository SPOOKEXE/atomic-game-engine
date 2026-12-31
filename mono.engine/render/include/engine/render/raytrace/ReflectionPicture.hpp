#pragma once

// How what is round a `ReflectionProbe` lies in its picture.
//
// Every way round the probe has a place on a square, folded as an octahedron with up in the middle. The
// colour is the light that comes from what stands there, the alpha how much of that way it fills; the
// rest is sky, which the picture leaves to the frame. The sharp square is at the left. To its right, one
// under the other, are copies each half as wide, blurred as a surface of more roughness shows them: the
// last for a roughness of one. `reflection-probes.glsl` reads them, and knows all of this from the
// height.
//
// @tier L9 · client

#include <cstdint>

namespace engine::render {
	// Where the copies lie in the picture, and its size.
	struct ReflectionPicture {
		// The last copy's side, and the texel round each that keeps a filtered read in it.
		static constexpr uint32_t LEAST_SIDE = 16, BORDER = 1;

		uint32_t Side = LEAST_SIDE, Levels = 1;
		// Texels.
		uint32_t Width = LEAST_SIDE + 2 * BORDER, Height = LEAST_SIDE + 2 * BORDER;

		uint32_t SideOf(uint32_t level) const {
			return Side >> level;
		}
		// The first texel of a copy, on its border.
		uint32_t LeftOf(uint32_t level) const {
			return level == 0 ? 0 : Side + 2 * BORDER;
		}
		uint32_t TopOf(uint32_t level) const {
			uint32_t top = 0;
			for (uint32_t before = 1; before < level; ++before)
				top += SideOf(before) + 2 * BORDER;
			return top;
		}
		// What a surface has to have for a copy to be the one it shows.
		float RoughnessOf(uint32_t level) const {
			return Levels > 1 ? float(level) / float(Levels - 1) : 0.0f;
		}
	};

	// The picture whose sharp square is that wide. A power of two, 32 at least.
	inline ReflectionPicture ReflectionPictureOf(uint32_t side) {
		ReflectionPicture picture;
		picture.Side = side;
		while (side >> picture.Levels >= ReflectionPicture::LEAST_SIDE)
			++picture.Levels;
		picture.Width = side + side / 2 + 4 * ReflectionPicture::BORDER;
		picture.Height = side + 2 * ReflectionPicture::BORDER;
		return picture;
	}
}
