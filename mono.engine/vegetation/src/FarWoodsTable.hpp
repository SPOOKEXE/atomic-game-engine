#pragma once

// Tells whoever draws a world how its woods look past the last tree: `scene::FarWoods`, made from
// `PlanetWoods` and the species of the layer.

#include <engine/scene/planets/FarWoods.hpp>
#include <engine/vegetation/Placement.hpp>
#include <engine/vegetation/Species.hpp>

#include <atomic>
#include <cstdint>
#include <memory>
#include <span>

namespace engine::vegetation {
	// How a layer is drawn: the metres from the eye at which its last ground cover, shrub and tree stand.
	struct PlantReach {
		float Grass = 0.0f, Shrubs = 0.0f, Trees = 0.0f;
		// `CrownShade` of the layer.
		float Shade = 0.0f;

		bool operator==(const PlantReach &) const = default;
	};

	// The tables for a layer on round ground, some 50 ms of work for each planet that has species of its
	// own, and 15 more for each tree, of which it grows three.
	//
	// @param species   Of the layer, with the biomes each belongs to on every planet, as `Generation` has
	// them.
	// @param cancelled Looked at between two tables.
	// @return Null if it was cancelled.
	// @threadsafe
	std::shared_ptr<const scene::FarWoods> MakeFarWoods(
		std::span<const SpeciesRecipe> species,
		std::span<const uint32_t> biomes,
		const PlacementSettings &settings,
		const PlantReach &reach,
		const std::atomic<bool> &cancelled
	);
	// How many tables the calling thread has made. A tick makes none.
	uint64_t FarWoodsMadeHere();
}
