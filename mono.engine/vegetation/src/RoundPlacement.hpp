#pragma once

// `PlacePlants` on a round body, by the same rules but for what a ball changes: distances run
// between feet, a species counts by its share of the biomes there, and up is out of the body.

#include "RoundSites.hpp"

#include <engine/vegetation/Placement.hpp>

#include <atomic>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::vegetation {

	// Appends the plants that stand in a square, in the order `PlacePlants` has.
	//
	// @param biomes   For each species, the biomes of a planet it belongs to, a bit for each
	//                 `scene::PlanetBiome`. One with none stands wherever its own climate is.
	// @param soil     Of the square's body.
	// @param demands  The sites each stratum needs, as `DemandOf` has them. One without any grows nothing.
	// @param altitude Gets the mean metres of their roots over the body's zero height.
	void PlaceRoundPlants(
		std::span<const SpeciesRecipe> species,
		std::span<const uint32_t> biomes,
		const PlacementSettings &settings,
		RoundSoil &soil,
		const std::array<StratumDemand, STRATUM_COUNT> &demands,
		ChunkKey key,
		int shift,
		std::vector<PlantInstance> &out,
		float &altitude,
		bool ground = true,
		const std::atomic<bool> *cancelled = nullptr
	);

	// The climate a plant has at a site, and the colour of the ground there.
	//
	// @param settings Whose own temperature, moisture and water mean nothing on a planet.
	//@{
	ClimateSample ClimateOf(const PlacementSettings &settings, const RoundSite &site);
	core::Color3 GroundColourOf(const PlacementSettings &settings, const RoundSite &site);
	//@}
}
