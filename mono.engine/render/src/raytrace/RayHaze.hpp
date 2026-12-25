#pragma once

// Boxes of haze, which are plants to a ray, and how low ones of a square become one.
//
// A ray pays for every box it enters, and a verge or a meadow strews twenty species over
// the same square: a box for the crowns and one for the stems of each made forty that lie in
// one another. What a ray meets in them is chance either way, by how much leaf there is, so
// one box with the leaf of all of them lets as much light by and shows the same colours on
// average. That holds where the boxes cover the same ground. A hedge along one side of a
// square keeps a box of its own, and so do trees.
//
// @tier L12 · client

#include <glm/vec3.hpp>

#include <array>
#include <cstdint>
#include <vector>

namespace engine::render {
	// The plants of one batch, or of several, in the frame of their field.
	struct PlantHaze {
		// Round the plants' leaves over the ground, and round their feet in height.
		glm::vec3 Low{0.0f}, High{0.0f};
		// Metres over the feet at which the leaves begin and end.
		float Bottom = 0.0f, Top = 0.0f;
		// The shadow of all of it together in square metres, on average over directions.
		float Shade = 0.0f;
		glm::vec3 Colour{0.0f};
		// The light a leaf sends out of its far side for each part off the near one, and the
		// part of a plant that is behind more of it.
		float Passes = 0.0f, Hides = 0.0f;
		bool Casts = false;
		// Whether it is of plants no higher than `LOW_PLANTS`, stems included.
		bool Short = false;
		// What its box is known by from one frame to the next.
		std::array<uint64_t, 4> Key{};

		// Leaf in a cubic metre, in square metres.
		float Density() const;
	};

	// Metres over its feet a low plant ends at. Rays that start among plants this short are
	// few, and any other goes through the whole height of them.
	inline constexpr float LOW_PLANTS = 2.0f;

	// Makes one box of the short plants that stand over the same ground of one field. The rest
	// are as they were. The order of the result goes by that of `plants` alone.
	std::vector<PlantHaze> MergeLowPlants(const std::vector<PlantHaze> &plants);
}
