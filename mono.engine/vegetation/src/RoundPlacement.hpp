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

	// Metres between two trees of a kind that stand one by one over the others.
	inline constexpr float GIANT_SPACING = 12.0f;

	// Where a kind of tree stands in the row that `scene::GroveShare` tells of, by the size of this number. It is
	// the same in every season.
	uint64_t GrovePlaceOf(const SpeciesRecipe &recipe);

	// How many of its `PLANT_VARIANTS` individuals each species of a body has. A far picture of one is a few
	// megabytes, and where three biomes meet, thirty species stand in one view. The more trees a biome has,
	// the fewer there are of each, for a wood of many kinds repeats itself less. It hangs on the species
	// alone, so no plant changes when somebody walks about.
	//
	// @param biomes The row of the body in `PlanetSpecies::Biomes`.
	std::vector<uint8_t>
	IndividualsOf(std::span<const SpeciesRecipe> species, std::span<const uint32_t> biomes);
	// Which of so many a plant is.
	//
	// @param individuals 2, 3, 4 or all.
	// @param drawn From 0 up to 1, without it.
	uint8_t IndividualOf(uint32_t individuals, float drawn);

	// Appends the plants that stand in a square, in the order `PlacePlants` has.
	//
	// @param biomes   `PlanetSpecies::Biomes`, of which it takes the row of the square's body. A species with
	//                 none stands wherever its own climate is.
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
