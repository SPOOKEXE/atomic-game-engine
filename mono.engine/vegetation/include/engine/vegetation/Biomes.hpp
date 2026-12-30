#pragma once

// Named sets of species that grow together.
//
// A biome is only a list: the climate still decides which of its species stand
// where, so a temperate forest thins into meadow on dry ground by itself.
//
// @tier L8 · shared

#include <span>
#include <string_view>

namespace engine::vegetation {

	// A named set of species that grow together.
	struct Biome {
		std::string_view Name;
		std::string_view Description;
		// Names of the built-in species that a layer named after the biome grows. The seven oldest
		// biomes keep the lists they had, so no world that is saved grows anything else.
		std::span<const std::string_view> Species;
		// The same for the biome of a planet: all that belong there. Nothing grows on ice.
		std::span<const std::string_view> Planet;
	};

	// Every built-in biome, sorted by name.
	std::span<const Biome> BuiltInBiomes();

	// The biome of that name, or null.
	const Biome *FindBiome(std::string_view name);
}
