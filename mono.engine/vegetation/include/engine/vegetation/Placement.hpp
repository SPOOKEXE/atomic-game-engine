#pragma once

// Decides which plant stands at each site.
//
// A layer offers sites: points on painted ground. Plants are placed in strata,
// tallest first. In each stratum a site picks a species by how well the climate
// there suits it, then plants too close to one of higher priority give way. Trees
// shade what stands under them, so the understory and ground cover beneath a
// closed crown are the species that bear shade.
//
// Every decision is a hash of the site's key and plain arithmetic. A region gives
// the same plants whether it is placed alone or as part of a larger one, on any
// thread and on any machine, so chunks meet without a seam and a server's trunks
// stand inside its clients' trees. The colours are the one exception: only looks
// read them.
//
// @tier L8 · shared

#include <engine/core/types/Color3.hpp>
#include <engine/core/types/Vector2.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/vegetation/Climate.hpp>
#include <engine/vegetation/Colour.hpp>
#include <engine/vegetation/Growth.hpp>
#include <engine/vegetation/Species.hpp>

#include <array>
#include <atomic>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::vegetation {

	// The place in the world of a position relative to `zero`.
	inline world::WorldPoint PlaceOf(const world::WorldPoint &zero, const core::Vector3 &position) {
		return {zero.X + position.X, zero.Y + position.Y, zero.Z + position.Z};
	}

	// How many individuals of one species are grown. Every plant in the world is
	// one of them, turned, scaled and tinted.
	inline constexpr uint32_t PLANT_VARIANTS = 6;

	// The most species one layer grows.
	inline constexpr size_t MAXIMUM_LAYER_SPECIES = 48;

	// A point a plant may stand on.
	struct PlantSite {
		core::Vector3 Position;
		core::Vector3 Normal{0.0f, 1.0f, 0.0f};
		// Share of full density here, above 0 and at most 1: a mask's paint. Sites
		// come already thinned by it, each kept with that chance, as `ScatterMask`
		// gives them.
		float Weight = 1.0f;
		// Names the site for as long as its ground stands. Everything random about
		// the plant comes from it.
		uint64_t Key = 0;
		// How high the water beside it stands for it, as `SampleClimate` takes it.
		float Water = NO_WATER;
		// Whether it lies in a gully or on a rib, as `SampleClimate` takes it.
		float Hollow = 0.0f;
	};

	// What a layer grows and how.
	struct PlacementSettings {
		uint64_t Seed = 1;
		// Where the sites' zero is in the world: its origin. Climate and patches
		// belong to the world's places, so moving the origin changes no plant.
		world::WorldPoint Zero;
		ClimateSettings Climate;
		GroundPalette Palette;
		// Share of the sites that suit a plant which get one.
		float Density = 1.0f;
		// 0 spring, 0.25 summer, 0.5 autumn, 0.75 winter.
		float Season = 0.25f;
	};

	// One plant.
	struct PlantInstance {
		uint64_t Key = 0;
		// Which species of the layer, and which grown individual of it.
		uint16_t Species = 0;
		uint8_t Variant = 0;
		Stratum Layer = Stratum::Ground;
		// Where its root is, already sunk into the ground.
		core::Vector3 Position;
		core::Vector3 Up{0.0f, 1.0f, 0.0f};
		// Turns about `Up`, 0 to 1.
		float Turn = 0.0f;
		float Scale = 1.0f;
		// Multiplies the leaves' own linear colour.
		core::Color3 Tint{1.0f, 1.0f, 1.0f};
	};

	// The rectangle on X and Z a call places plants in, lower edge inclusive.
	struct PlacementArea {
		core::Vector2 Minimum;
		core::Vector2 Maximum;

		bool Contains(const core::Vector3 &point) const {
			return point.X >= Minimum.X && point.X < Maximum.X && point.Z >= Minimum.Y && point.Z < Maximum.Y;
		}
		PlacementArea Grown(float margin) const {
			return {{Minimum.X - margin, Minimum.Y - margin}, {Maximum.X + margin, Maximum.Y + margin}};
		}
	};

	// The sites one stratum needs: how far apart, and how far beyond the area.
	struct StratumDemand {
		// Zero when no species of the layer is in the stratum.
		float Spacing = 0.0f;
		float Margin = 0.0f;
	};

	// What `PlacePlants` must be offered for a set of species, by stratum. Sites
	// further out than the margin change nothing inside the area.
	//
	// @param ground False asks for the woody strata alone, which reach less far
	//               when no ground cover has to know their shade.
	std::array<StratumDemand, STRATUM_COUNT>
	DemandOf(std::span<const SpeciesRecipe> species, float density, bool ground = true);

	// The sites of each stratum, covering the area and its margin.
	using StratumSites = std::array<std::span<const PlantSite>, STRATUM_COUNT>;

	// Places plants on `sites`, appending those that stand inside `area` to `out`
	// in a fixed order: by stratum, then by key.
	//
	// @param species   At most `MAXIMUM_LAYER_SPECIES`, each passed by `ClampSpecies`.
	// @param ground    False skips ground cover, which a server never needs.
	// @param cancelled Polled now and then; once true, the call returns early and leaves `out` partial.
	// @threadsafe
	void PlacePlants(
		std::span<const SpeciesRecipe> species,
		const PlacementSettings &settings,
		const StratumSites &sites,
		const PlacementArea &area,
		std::vector<PlantInstance> &out,
		bool ground = true,
		const std::atomic<bool> *cancelled = nullptr
	);

	// The individual `variant` of a species in a season. A layer's seed takes part,
	// so two layers of one species grow different trees.
	GrowthRequest VariantRequest(const SpeciesRecipe &recipe, uint64_t seed, uint32_t variant, float season);

	// The age of an individual: variants run from young to full grown.
	float VariantAge(const SpeciesRecipe &recipe, uint32_t variant);

	// Radius on the ground of a plant's crown.
	float CrownRadius(const SpeciesRecipe &recipe, uint32_t variant, float scale);

	// Share of its leaves a species has in a season, 0 to 1.
	float LeavesInSeason(const SpeciesRecipe &recipe, float season);
	// How far its leaves have turned to their autumn colour, 0 to 1.
	float AutumnInSeason(const SpeciesRecipe &recipe, float season);
	// The recipe with its leaves in the colour of the season. A plant's own tint can only brighten its mesh
	// a little, so dark summer leaves turn to autumn in the mesh, in eight steps, and by tint the rest of the
	// way.
	SpeciesRecipe InSeason(SpeciesRecipe recipe, float season);
	// The linear colour of a full grown plant's leaves from some metres off. A mesh goes from the colour of
	// its leaves to their accent, and what the sun reaches has more of the second. A tree's are no lighter
	// than its `LeafColour`, for a crown shades itself.
	core::Color3 SeenLeaves(const SpeciesRecipe &recipe);
	// What that is to be on a round body, where whole countries are seen at once and a plant of another green
	// than its ground is a dot: more than half of the ground's colour is in the leaves of low plants.
	// Trees have as much of it as their `GroundTint` says.
	//
	// @param ground As `GroundColour` has it.
	// @param own    How much of its own colour a plant keeps on top, up to 1 for all of it.
	core::Color3 LeavesOnGround(const SpeciesRecipe &recipe, const core::Color3 &ground, float own = 0.0f);
	// Whether its flowers are open.
	bool BloomsInSeason(const SpeciesRecipe &recipe, float season);
}
