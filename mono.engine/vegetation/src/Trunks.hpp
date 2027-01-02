#pragma once

// The wood of a plant that is worked out twice: once to be drawn, and once to be walked
// into on machines that draw nothing. Both come from here, so a trunk is solid where it
// is seen.
//
// Whoever draws passes the C library's sines, which differ in the last bit between
// machines. `TrunksOf` passes `EVEN_CIRCLE`, which does not.

#include <engine/vegetation/Growth.hpp>

#include <cstdint>
#include <vector>

namespace engine::vegetation {

	// Where the sines come from. Radians in, and the rest is `+ - * / sqrt`.
	struct Circle {
		float (*Sine)(float);
		float (*Cosine)(float);
	};
	// The C library's, for looks.
	extern const Circle LOOKS_CIRCLE;
	// The same bits on every machine.
	extern const Circle EVEN_CIRCLE;

	// The recipe of one individual, whose crown differs from the species' as `CrownVariation` says.
	SpeciesRecipe IndividualOf(const SpeciesRecipe &recipe, uint64_t seed);

	// One stem, or one of the arms it forks into.
	struct Bole {
		std::vector<core::Vector3> Points;
		// A radius at each point. For a stem that does not fork the drawn one is thinner where
		// branches have left it, as the pipe model says, and `Girth` is what swells it.
		std::vector<float> Radii;
		std::vector<float> Girth;
		// Index of the bole it grew from, or -1 for one that stands on the ground.
		int Parent = -1;
		// How many forks are below it.
		uint32_t Forks = 0;
		// Whether nothing forks from it any more, so it carries the crown.
		bool Last = true;
		// Which stem of the plant it belongs to, and its place in the wind's cycle.
		uint32_t Stem = 0;
		float Phase = 0.0f;
	};

	// One root above the ground, from the stem down to its foot.
	struct SurfaceRoot {
		// Where it leaves the stem, on the stem's middle.
		core::Vector3 From;
		// Level, and as long as one.
		core::Vector3 Out;
		float Reach = 0.0f;
		float Radius = 0.0f;
		float Phase = 0.0f;

		// The middle of its upper edge, `share` of the way from the stem, 0 to 1. A stilt
		// (`web` 0) leaves level and comes down upright, and a buttress (`web` 1) runs down the
		// stem and ends level.
		core::Vector3 At(float share, float web) const;
	};

	struct Framework {
		std::vector<Bole> Boles;
		std::vector<SurfaceRoot> Roots;
	};

	// The stems, arms and roots of a tree or shrub, with parents before their children.
	Framework RaiseStems(const SpeciesRecipe &recipe, const GrowthRequest &request, const Circle &circle);

	// How far a palm leans for each metre of its height, and the middle of its stem at
	// `share` of the height.
	core::Vector3 PalmLean(const SpeciesRecipe &recipe, const GrowthRequest &request, const Circle &circle);
	core::Vector3 PalmStemAt(const core::Vector3 &lean, float height, float share);

	// The body of a cactus, which comes first, and its arms.
	struct CactusColumn {
		std::vector<core::Vector3> Path;
		float Radius = 0.0f;
	};
	std::vector<CactusColumn>
	CactusColumns(const SpeciesRecipe &recipe, const GrowthRequest &request, const Circle &circle);
}
