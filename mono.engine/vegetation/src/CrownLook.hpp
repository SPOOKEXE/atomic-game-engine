#pragma once

// What the crowns of a species send to an eye far off, beside an even cover of their leaves.

#include <engine/core/types/Color3.hpp>
#include <engine/vegetation/Species.hpp>

#include <cstdint>

namespace engine::vegetation {
	// For each colour what an eye over a wood of them sees, by the mean green that they are tinted to have,
	// `SeenLeaves`. Leaves that stand close shade each other, as `crown-shade.glsl` has it, so a dense dark
	// fir comes out at half of what a loose spruce does, and a crown with lighter leaves at its outside is
	// lighter.
	//
	// Grows some of the individuals that the layer draws: some 10 to 25 milliseconds of work.
	//
	// @param seed   Of the layer.
	// @param season The same.
	// @threadsafe
	core::Color3 CrownLook(const SpeciesRecipe &recipe, uint64_t seed, float season);
}
