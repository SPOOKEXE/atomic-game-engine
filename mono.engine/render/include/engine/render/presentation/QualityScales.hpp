#pragma once

// What the player's `scene::QualityLevel` does to a picture: one table of scales.
//
// The renderer multiplies what a game asked for by them where it reads it. Nothing is
// written into a world, so a game reads its own distances back at every level.
//
// @tier L12 · client
// @since v0.29

#include <engine/scene/environment/PlayerGraphics.hpp>

namespace engine::render {

	// Every scale of `scene::QualityLevel::Game` changes nothing.
	struct QualityScales {
		// Of the distances where a coarser mesh takes over, and then an impostor, for parts,
		// instance groups and plants.
		float Detail = 1.0f;
		// How far low plants reach, and where the far grass of the ground takes over from them.
		// Trees and bushes keep their reach, since far woods begin where they end.
		float Cover = 1.0f;
		// How tall that far grass counts. Nought leaves the ground flat in its colour.
		float FarGrass = 1.0f;
		// The share of low plants that already end half that way, which thins them out.
		float Thinned = 0.0f;
		// Of `Lighting.ShadowDistance`.
		float Shadows = 1.0f;
		// Of `Lighting.FineShadowDistance`. Nought leaves the fine map out.
		float FineShadows = 1.0f;

		bool operator==(const QualityScales &) const = default;
	};

	const QualityScales &QualityScalesOf(scene::QualityLevel level);
}
