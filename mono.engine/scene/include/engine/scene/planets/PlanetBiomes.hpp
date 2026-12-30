#pragma once

// The biomes of a round body by name, and how much of each a place has.
//
// A biome is a wish for a temperature, a moisture and, for two of them, water near by. Its ends
// are soft and there is no border: a place has shares of several, which add up to one. The
// ground, the plants and `TerrainPlanet:GetBiomeAt` all read this one table, with the same bits
// on every machine.
//
// @tier L7 · shared

#include <engine/scene/planets/PlanetGround.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace engine::scene {
	// By their place in `PlanetBiomeTable`. New ones go last: plants keep them as bits.
	enum class PlanetBiome : uint8_t {
		Ice,
		Tundra,
		BorealForest,
		ColdSteppe,
		TemperateForest,
		TemperateRainForest,
		Meadow,
		DryScrub,
		Desert,
		Savanna,
		DryTropicalForest,
		RainForest,
		Wetland,
		TropicalShore,
	};
	inline constexpr size_t PLANET_BIOMES = 14;

	// What a biome wants. It is all there between the two ends, and gone some way past them.
	struct PlanetBiomeWish {
		std::string_view Name;
		// Mean degrees Celsius.
		//@{
		float Coldest = -1000.0f;
		float Warmest = 1000.0f;
		//@}
		// As `PlanetClimate` has it.
		//@{
		float Driest = -10.0f;
		float Wettest = 10.0f;
		//@}
		// Metres over the nearest water up to which it lies, or zero for one that asks for none.
		float OverWater = 0.0f;
	};
	std::span<const PlanetBiomeWish, PLANET_BIOMES> PlanetBiomeTable();

	// The biome of that name, or `PLANET_BIOMES`.
	size_t FindPlanetBiome(std::string_view name);

	// The share of each biome, 0 to 1. They add up to one, and most are zero.
	using PlanetBiomeShares = std::array<float, PLANET_BIOMES>;

	// Far from any water, for `overWater`.
	inline constexpr float NO_PLANET_WATER = 1.0e6f;

	// @param overWater Metres that the place lies over the sea or a lake beside it.
	// @threadsafe
	PlanetBiomeShares PlanetBiomesOf(const PlanetClimate &climate, float overWater = NO_PLANET_WATER);

	// The biomes of the land at a place.
	//
	// @param way    From the middle to the place, of length one.
	// @param height Of the ground there, in metres over the planet's `Radius`.
	// @threadsafe
	PlanetBiomeShares PlanetBiomesAt(const PlanetGround &ground, const PlanetPlace &way, double height);

	// Metres to add to a height over a lake for the way to its shore, by `PlanetLake::Share`. So a
	// lake begins to count little by little, and not with the first of its cells in reach.
	double PlanetLakeAway(double share);

	// Metres that a height lies over the sea or the lake round a place, whichever is less.
	// @threadsafe
	float PlanetOverWaterAt(const PlanetGround &ground, const PlanetPlace &way, double height);
}
