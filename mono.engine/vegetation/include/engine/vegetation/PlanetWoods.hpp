#pragma once

// How the woods of a round body lie on it: how much of a place is under crowns, and what those
// look like as one mass. Placement asks this for every site of a tree, so whoever draws a wood
// from too far away for trees has its rims, its copses and its open land in the same places.
//
// @tier L8 · shared

#include <engine/core/types/Color3.hpp>
#include <engine/scene/planets/FarWoods.hpp>
#include <engine/scene/planets/PlanetBiomes.hpp>
#include <engine/scene/planets/PlanetGround.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace engine::vegetation {
	// How trees stand in a biome.
	enum class WoodStand : uint8_t {
		None,
		// Thinly all over, as `Spacing` and `Abundance` have it.
		Thin,
		// In copses with open land between them.
		Copses,
		Closed,
	};

	// The trees of one biome as one mass, measured on what the species of this module grow. A test
	// measures them again.
	struct BiomeWood {
		WoodStand Stands = WoodStand::None;
		// The share of level ground under crowns where the wood is whole: in a forest and in a copse,
		// and all over where trees stand thinly.
		float Cover = 0.0f;
		// Metres, of a crown and of a tree, by the ground each crown covers.
		//@{
		float CrownWidth = 0.0f;
		float Height = 0.0f;
		//@}
		// Of the leaves, in linear light and without any shade.
		core::Color3 Colour{0.0f, 0.0f, 0.0f};
	};
	// By `scene::PlanetBiome`.
	std::span<const BiomeWood, scene::PLANET_BIOMES> BiomeWoods();

	// The wood at a place, blended from its biomes by the ground each covers.
	struct WoodSample {
		// The share of ground under crowns, near the place and not on the very point.
		float Cover = 0.0f;
		float CrownWidth = 0.0f;
		float Height = 0.0f;
		core::Color3 Colour{0.0f, 0.0f, 0.0f};
	};

	class PlanetWoods {
	  public:
		// @param seed Of the layer's placement: `PlacementOf(layer).Seed`.
		explicit PlanetWoods(uint64_t seed) : Shift(scene::WoodShiftOf(seed)) {}

		// The biomes there as trees and shrubs have them: of a biome with a small share fewer than that, and
		// under a tenth none, for a few trees of the next land all over a meadow make another land of it. The
		// others share its part, so that a wood is as dense where several biomes meet.
		static scene::PlanetBiomeShares WoodySharesOf(const scene::PlanetBiomeShares &shares);

		// The share of land under forests and copses, for a place with these biomes. What stands
		// thinly is not in it.
		static float PartOf(const scene::PlanetBiomeShares &shares);

		// The share of the biomes there whose trees stand crown to crown, in forests or in copses.
		static float ClosedIn(const scene::PlanetBiomeShares &shares);

		// How much of the whole wood stands at a very place: 1 in a forest and in a copse, 0 in the
		// open, and less than one only on some metres of rim. `scene::WoodedAt` says how they lie.
		//
		// @param foot Metres from the middle of the body, at its zero height.
		float WoodedAt(const scene::PlanetBiomeShares &shares, const scene::PlanetPlace &foot) const;

		// How thick trees stand at a very place by how thick they do on average, where they have room:
		// `scene::GroupedAt`.
		float GroupedAt(const scene::PlanetBiomeShares &shares, const scene::PlanetPlace &foot) const;

		// How much of what grows at the edge of the water stands there on a hot coast: all of it on some
		// stretches 200 m long, and on as many others nothing, up to some three metres over the water. There
		// the beach is bare. 1 everywhere else.
		//
		// @param overWater Metres, as `scene::PlanetOverWaterAt` has it.
		float StrandAt(
			const scene::PlanetBiomeShares &shares, const scene::PlanetPlace &foot, float overWater
		) const;

		// The wood at a place, as an eye far off sees it.
		//
		// @param slope     Degrees from level.
		// @param overWater Metres over the sea or a lake, as `scene::PlanetOverWaterAt` has it.
		WoodSample
		At(const scene::PlanetBiomeShares &shares,
		   const scene::PlanetPlace &foot,
		   float slope = 0.0f,
		   float overWater = scene::NO_PLANET_WATER) const;

	  private:
		scene::WoodShift Shift;
	};
}
