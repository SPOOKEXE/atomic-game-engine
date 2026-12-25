#pragma once

// The `Island` ground generator.

#include <cstdint>

namespace engine::scene::detail {
	// One mountainous island about 130 km across, round the world's zero, with a sea
	// bed round it. Height zero is the water line. Made for a `VerticalExtent` of
	// 2400 m, where a beach is a few tens of metres wide.
	//
	// @return -1 to 1 of the vertical extent.
	float IslandHeight(uint64_t seed, double x, double z);
}
