#pragma once

// Tells whoever draws a world how its woods look past the last tree: `scene::FarWoods`, made from
// `PlanetWoods` and the species of the layer.

#include <engine/scene/planets/FarWoods.hpp>
#include <engine/vegetation/Placement.hpp>
#include <engine/vegetation/Species.hpp>

#include <cstdint>
#include <memory>
#include <span>

namespace engine::vegetation {
	// Metres from the eye at which the last ground cover, shrub and tree of a layer stand.
	struct PlantReach {
		float Grass = 0.0f, Shrubs = 0.0f, Trees = 0.0f;

		bool operator==(const PlantReach &) const = default;
	};

	// The table for a layer on round ground.
	//
	// @param species Of the layer, with the biomes of a planet each belongs to, as `Generation` has
	//                them.
	std::shared_ptr<const scene::FarWoods> MakeFarWoods(
		std::span<const SpeciesRecipe> species,
		std::span<const uint32_t> biomes,
		const PlacementSettings &settings,
		const PlantReach &reach
	);
}
