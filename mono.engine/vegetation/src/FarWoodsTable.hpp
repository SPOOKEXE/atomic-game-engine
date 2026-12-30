#pragma once

// Tells whoever draws a world how its woods look past the last tree: `scene::FarWoods`, made from
// `PlanetWoods` and the species of the layer.

#include <engine/scene/planets/FarWoods.hpp>
#include <engine/vegetation/Species.hpp>

#include <cstdint>
#include <memory>
#include <span>

namespace engine::vegetation {
	// The table for a layer on round ground.
	//
	// @param species Of the layer, with the biomes of a planet each belongs to, as `Generation` has
	//                them.
	// @param seed    Of its placement.
	// @param density Of its placement.
	// @param from    Metres from the eye at which its last tree stands.
	std::shared_ptr<const scene::FarWoods> MakeFarWoods(
		std::span<const SpeciesRecipe> species,
		std::span<const uint32_t> biomes,
		uint64_t seed,
		float density,
		float from
	);
}
