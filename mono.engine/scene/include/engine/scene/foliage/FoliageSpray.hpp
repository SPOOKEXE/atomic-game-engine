#pragma once

// A leaf of a plant's mesh that is drawn as a spray: a twig with small leaves on both
// sides, cut out of the one leaf by `foliage-spray.glsl`. Four corners show nine leaves
// that way. What reads a mesh on the host sees no holes, so it takes a leaf that covers
// as much instead.
//
// @tier L7 · shared

#include <algorithm>

namespace engine::scene {

	// What the tissue of a vertex says for a spray, in the last number of attribute 1. Both
	// count as leaf, which is all from 0.95 to 1.5.
	//
	// @since v0.28
	//@{
	inline constexpr float FOLIAGE_SPRAY = 1.2f;
	inline constexpr float FOLIAGE_LOBED_SPRAY = 1.35f;
	//@}

	inline constexpr bool IsFoliageSpray(float tissue) {
		return tissue > 1.1f && tissue < 1.5f;
	}

	// The share of its leaf that a spray covers. Measured on the shader's outline, over a
	// thousand of them.
	//
	// @since v0.28
	inline constexpr float FOLIAGE_SPRAY_FILL = 0.65f;

	// Moves the corners of one triangle of a spray that stand beside its twig toward it, so the
	// triangle covers what the spray does. A leaf of two triangles that share its twig keeps
	// its shape: each beside corner belongs to one of them.
	//
	// @param corners The three positions, with `+`, `-` and `*` by a float.
	// @param across  Where each is across the leaf, 0 to 1 with the twig at a half.
	// @param along   Where each is along it.
	template <class Vector>
	void NarrowFoliageSpray(Vector *const (&corners)[3], const float (&across)[3], const float (&along)[3]) {
		for (int at = 0; at < 3; ++at) {
			const float aside = across[at] - 0.5f;
			if (aside > -0.01f && aside < 0.01f) continue;
			const int one = (at + 1) % 3, two = (at + 2) % 3;
			const float rise = along[two] - along[one];
			if (rise > -1e-4f && rise < 1e-4f) continue;
			const float way = std::clamp((along[at] - along[one]) / rise, 0.0f, 1.0f);
			const Vector twig = *corners[one] + (*corners[two] - *corners[one]) * way;
			*corners[at] = twig + (*corners[at] - twig) * FOLIAGE_SPRAY_FILL;
		}
	}
}
