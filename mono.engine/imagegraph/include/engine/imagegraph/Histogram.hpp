#pragma once

// How often each value occurs in an image, and the input range a levels node needs to
// stretch it.
//
// @tier L9 · shared

#include <engine/imagegraph/Document.hpp>

#include <array>
#include <cstdint>

namespace engine::imagegraph {
	// 256 equal bins for each channel, over the pixels that are not fully transparent. Alpha
	// is counted over the same pixels.
	struct Histogram {
		// Pixels in each bin, by channel in red, green, blue, alpha order.
		std::array<std::array<uint32_t, 256>, 4> Bins{};
		// Pixels counted.
		uint64_t Pixels = 0;
	};
	// Counts an RGBA8 image. An image of another format counts nothing.
	Histogram Measure(const Image &image);
	// The lowest and highest colour value, from 0 to 1, left after the `clip` darkest and
	// brightest share of each channel is ignored. An empty or flat image gives {0, 1}.
	std::array<double, 2> LevelsRange(const Histogram &histogram, double clip = 0.001);
}
