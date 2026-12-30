#pragma once

// The climate of a round body as a cube picture, for shaders.
//
// A texel is what `PlanetGround::ClimateAt` says at its middle, less what latitude and height
// alone give: that is cheap enough to work out for each pixel, and a mountain is narrower than a
// texel. So the ground, its plants and the picture agree but for what is finer than a texel.
//
// @tier L7 · shared

#include <engine/scene/planets/PlanetGround.hpp>

#include <cstdint>
#include <span>

namespace engine::scene {
	// Moisture, then how hard the rock is, each from 0 to 255, then by how much its borders waver:
	// 128 is not at all, and 1 and 255 are `PLANET_PICTURE_WAVER` degrees. The last is 255.
	struct PlanetTexel {
		uint8_t Moisture = 128;
		uint8_t Rock = 128;
		uint8_t Waver = 128;
		uint8_t Whole = 255;

		bool operator==(const PlanetTexel &) const = default;
	};
	inline constexpr float PLANET_PICTURE_WAVER = 8.0f;
	// Metres up for a metre along that 255 stands for where the picture has the relief.
	inline constexpr float PLANET_PICTURE_STEEPEST = 0.75f;

	// Whether the picture of a body has its relief in place of the moisture and the waver, which a
	// body with craters and no air has none of: how steeply the ground falls to the east in `Moisture`
	// and to the north in `Waver`, 128 for level. From space its craters are finer than its chunks.
	bool PlanetPictureHasRelief(const PlanetGround &ground);

	// @param way Of length one.
	// @threadsafe
	PlanetTexel PlanetTexelAt(const PlanetGround &ground, const PlanetPlace &way);

	// How many texels a face should have along a side: half the cells of the map, and enough for
	// the noise of a body without one. Zero for a small body with craters and no air, which is the
	// same dust all over and needs no picture: no moisture, half hard rock and no waver.
	uint32_t PlanetPictureSide(const PlanetGround &ground);

	// The way through a texel's middle. Faces, rows and columns run as those of a cube picture on
	// the device: +X, -X, +Y, -Y, +Z, -Z.
	PlanetPlace PlanetPictureWay(uint32_t side, uint32_t face, uint32_t row, uint32_t column);

	// The way east at a place of a ball, of length one. The way north is `way` times that.
	PlanetPlace PlanetEastOf(const PlanetPlace &way);

	// Paints some whole rows of a picture. A row takes about 2 ms with a map and faces of 1024.
	//
	// @param first The first row, counted through all faces.
	// @param out   A whole number of rows of `side` texels.
	// @threadsafe
	void
	PaintPlanetPicture(const PlanetGround &ground, uint32_t side, uint32_t first, std::span<PlanetTexel> out);
}
