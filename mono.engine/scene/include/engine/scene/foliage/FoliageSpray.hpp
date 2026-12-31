#pragma once

// A leaf of a plant's mesh whose outline `foliage-spray.glsl` cuts out of its four corners.
// It is a spray, a twig with nine small leaves on both sides, a fine spray with nine such twigs in
// their place, the needles of a fir's twig, or one broad leaf with a round and toothed rim. What reads a mesh
// on the host sees no holes, so it takes a leaf that covers as much instead.
//
// @tier L7 · shared

#include <algorithm>

namespace engine::scene {

	// What the tissue of a vertex says for a cut leaf, in the last number of attribute 1. All
	// count as leaf, which is from 0.95 to 1.5.
	//
	// @since v0.28
	//@{
	inline constexpr float FOLIAGE_BROAD_LEAF = 1.06f;
	inline constexpr float FOLIAGE_NEEDLES = 1.13f;
	inline constexpr float FOLIAGE_SPRAY = 1.2f;
	inline constexpr float FOLIAGE_LOBED_SPRAY = 1.35f;
	inline constexpr float FOLIAGE_FINE_SPRAY = 1.45f;
	// Many small leaves in no order, for the wide corners of a crown further off.
	inline constexpr float FOLIAGE_BOUGH = 1.49f;
	//@}

	// The share of its four corners that a leaf covers once it is cut. Measured on the shader's
	// outlines, for a spray over a thousand of them.
	//
	// @since v0.28
	//@{
	inline constexpr float FOLIAGE_SPRAY_FILL = 0.65f;
	inline constexpr float FOLIAGE_BROAD_FILL = 0.76f;
	inline constexpr float FOLIAGE_NEEDLES_FILL = 0.49f;
	inline constexpr float FOLIAGE_FINE_SPRAY_FILL = 0.53f;
	inline constexpr float FOLIAGE_BOUGH_FILL = 0.54f;
	inline constexpr float FoliageFill(float tissue) {
		return !(tissue > 1.03f && tissue < 1.5f) ? 1.0f
			   : tissue < 1.1f					  ? FOLIAGE_BROAD_FILL
			   : tissue < 1.16f					  ? FOLIAGE_NEEDLES_FILL
			   : tissue > 1.47f					  ? FOLIAGE_BOUGH_FILL
			   : tissue > 1.4f					  ? FOLIAGE_FINE_SPRAY_FILL
												  : FOLIAGE_SPRAY_FILL;
	}
	//@}

	// Moves the corners of one triangle of a cut leaf that stand beside its midrib toward it, so
	// the triangle covers what the leaf does. A leaf of two triangles that share its midrib keeps
	// its shape: each beside corner belongs to one of them.
	//
	// @param fill    Which share of the triangle that is, see `FoliageFill`.
	// @param corners The three positions, with `+`, `-` and `*` by a float.
	// @param across  Where each is across the leaf, 0 to 1 with the midrib at a half.
	// @param along   Where each is along it.
	template <class Vector>
	void NarrowFoliageLeaf(
		Vector *const (&corners)[3], const float (&across)[3], const float (&along)[3], float fill
	) {
		for (int at = 0; at < 3; ++at) {
			const float aside = across[at] - 0.5f;
			if (aside > -0.01f && aside < 0.01f) continue;
			const int one = (at + 1) % 3, two = (at + 2) % 3;
			const float rise = along[two] - along[one];
			if (rise > -1e-4f && rise < 1e-4f) continue;
			const float way = std::clamp((along[at] - along[one]) / rise, 0.0f, 1.0f);
			const Vector rib = *corners[one] + (*corners[two] - *corners[one]) * way;
			*corners[at] = rib + (*corners[at] - rib) * fill;
		}
	}
}
