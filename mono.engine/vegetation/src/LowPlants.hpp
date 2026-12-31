#pragma once

// How shrubs and ground cover stand in a climate, on average, for whoever draws them from too far away for
// plants. It follows from the species a layer grows by the rules that `Placement.cpp` places them by,
// so there is no number of any biome in it.

#include <engine/core/types/Color3.hpp>
#include <engine/scene/planets/PlanetBiomes.hpp>
#include <engine/vegetation/Placement.hpp>
#include <engine/vegetation/Species.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::vegetation {
	// The plants of one stratum. Means are by the ground that each plant covers.
	struct LowStand {
		// The share of the ground inside the outline of a plant.
		float Cover = 0.0f;
		// The share of the ground that their leaves hide from straight above.
		float Hides = 0.0f;
		// How many stand on a square metre.
		float Number = 0.0f;
		// Metres.
		//@{
		float Width = 0.0f, Height = 0.0f;
		//@}
		// Linear, of all of them, and of those that are darker than the mean.
		//@{
		core::Color3 Colour{0.0f, 0.0f, 0.0f}, Darker{0.0f, 0.0f, 0.0f};
		//@}
		// How much of the cover are shrubs that gather in bushes.
		float Bushes = 0.0f;
		// How much of the cover the darker ones are.
		float Dark = 0.0f;
	};

	class LowPlants {
	  public:
		// @param species Of the layer. They have to outlive this.
		// @param biomes  Which biomes of a planet each belongs to, a bit for each.
		LowPlants(
			std::span<const SpeciesRecipe> species,
			std::span<const uint32_t> biomes,
			const PlacementSettings &settings
		);

		// The shrubs of a place, or its ground cover, out of the shade of trees, where nothing was painted
		// and the land is even.
		//
		// @param stratum `Stratum::Understory` or `Stratum::Ground`.
		// @param water   Metres over the water.
		// @threadsafe
		LowStand
		At(Stratum stratum,
		   const scene::PlanetBiomeShares &shares,
		   const scene::PlanetClimate &climate,
		   float water) const;

	  private:
		// What of a species is the same in every climate.
		struct Kind {
			const SpeciesRecipe *Recipe = nullptr;
			uint32_t Biomes = 0;
			// Of its outline, where it is well: the mean square of the radius, and the radius and the height
			// by that square.
			float Square = 0.0f, Radius = 0.0f, Height = 0.0f;
			// Square metres that its leaves hide from above if none lies over another, and how much of the
			// colour is that of its petals.
			float Leaves = 0.0f, Petals = 0.0f;
		};
		std::array<std::vector<Kind>, STRATUM_COUNT> Kinds;
		// Metres between the sites of each stratum.
		std::array<float, STRATUM_COUNT> Apart{};
		PlacementSettings Settings;
	};
}
