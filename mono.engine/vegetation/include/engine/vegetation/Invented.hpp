#pragma once

// Species that no other world has, made up from a seed.
//
// An invented species is a recipe like any other: it can be changed, stored and
// grown. The biome bounds it. Cold gives needles and narrow crowns that shed snow,
// dry gives small leaves and stout stems, wet and warm gives height and wide leaves.
// Height, stem, crown, branches, leaves and spacing follow from each other, as they
// do in real plants.
//
// Pure, with integer hashes and `+ - * / sqrt` only, so every machine that knows the
// seed has the same recipe to the bit and none has to be sent.
//
// @tier L8 · shared

#include <engine/vegetation/Species.hpp>

#include <cstdint>
#include <optional>
#include <string_view>

namespace engine::vegetation {

	// How many species of its own a biome has: trees come first, then shrubs, then
	// ground cover. Zero for a biome nobody knows and for one where nothing grows.
	//
	// @threadsafe
	uint32_t InventedSpeciesCount(std::string_view biome);

	// Species `number` of a biome under `seed`.
	//
	// The first `InventedSpeciesCount` numbers make one stand, and further ones go through
	// trees, shrubs and ground cover again. No two of the first 32 numbers of any two
	// biomes share a name.
	//
	// @param biome       A name of `BuiltInBiomes`.
	// @param strangeness 0 has the colours and shapes of Earth. 1 has leaves of any
	//                    colour and crowns that no tree here has. Only looks follow from it:
	//                    niche, spacing and height do not.
	// @return Nothing for a biome that is unknown or bare.
	// @threadsafe
	std::optional<SpeciesRecipe>
	InventSpecies(uint64_t seed, std::string_view biome, uint32_t number, float strangeness = 0.0f);
}
