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
		// Names of built-in species.
		std::span<const std::string_view> Species;
	};

	// Every built-in biome, sorted by name.
	std::span<const Biome> BuiltInBiomes();

	// The biome of that name, or null.
	const Biome *FindBiome(std::string_view name);
}
