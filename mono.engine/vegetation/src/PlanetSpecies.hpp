#pragma once

#include <engine/vegetation/Species.hpp>

#include <vector>

namespace engine::vegetation {

	// Adds the species of the biomes only a planet has to `all`, which holds the older ones: some
	// start from those.
	void AddPlanetSpecies(std::vector<SpeciesRecipe> &all);
}
