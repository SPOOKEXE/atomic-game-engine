#pragma once

// How the baked light of a `LightProbeVolume` lies in its picture.
//
// Every probe has two squares of directions, folded as an octahedron: the light a surface that
// faces that way gets, over pi, with whether the probe is of use in the alpha; and the mean
// distance to what is that way, with the mean of its square. The first of all probes fill the top
// half of the picture and the second the bottom half. `bounced-light.glsl` reads them.
//
// @tier L9 · client

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace engine::render {
	// Where the squares of each probe lie in the picture, and its size.
	struct ProbePicture {
		// The directions along one side of a square, and that side with a texel round it, which
		// keeps a filtered read from meeting the next probe.
		static constexpr uint32_t SIDE = 8, TILE = SIDE + 2;
		// Paths through each direction that ask how far off things are.
		static constexpr uint32_t DISTANCE_SAMPLES = 64;

		// Probes in one row, and rows of them.
		uint32_t Across = 1, Down = 1;
		// Texels.
		uint32_t Width = TILE, Height = 2 * TILE;
	};

	// The picture for so many probes, near to square.
	inline ProbePicture ProbePictureOf(uint32_t probes) {
		ProbePicture picture;
		if (probes == 0) return picture;
		picture.Across = std::min(uint32_t(std::ceil(std::sqrt(2.0 * double(probes)))), probes);
		picture.Down = (probes + picture.Across - 1) / picture.Across;
		picture.Width = picture.Across * ProbePicture::TILE;
		picture.Height = picture.Down * 2 * ProbePicture::TILE;
		return picture;
	}
}
