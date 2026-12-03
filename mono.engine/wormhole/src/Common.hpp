#pragma once

// Helpers the surface march, riders and traversal share. One copy, so the
// module's unity build (release, bench) sees each name once.

#include <engine/wormhole/March.hpp>
#include <engine/wormhole/Shape.hpp>

#include <algorithm>

namespace engine::wormhole::detail {
	// Settling a point onto the surface gives up after this many iterations.
	inline constexpr int SETTLE_ITERATIONS = 64;
	// A failed step is retried at half length this many times.
	inline constexpr int STEP_HALVINGS = 8;

	// The library's length floor and cap.
	inline double Floor(double length) {
		if (!(length >= MINIMUM_LENGTH)) return MINIMUM_LENGTH;
		return std::min(length, MAXIMUM_LENGTH);
	}

	// Whether a surface state is on a flat sheet, past the rim blend.
	inline bool OnFlatSheet(const WormholeShape &shape, const SurfaceState &state) {
		return ThroatDistance(shape, state.Position) > EffectiveSoftness(shape) + 1e-9 * FeatureLength(shape);
	}

	// The part of `vector` tangent to the surface with unit `normal`.
	inline Double4 Tangent(Double4 vector, Double4 normal) {
		return vector - normal * vector.Dot(normal);
	}
}
