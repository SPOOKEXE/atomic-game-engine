#pragma once

// `VegetationLayer`: what grows on one painted mask, as an instance in the world.
//
// The instance holds a recipe, never plants. Saving or replicating a layer costs
// a few hundred bytes, and every machine that holds it grows the same plants
// around its own viewers; `Streaming.hpp` does that.
//
// @tier L8 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/vegetation/Placement.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::vegetation {

	// What grows, where, and how far it is drawn.
	//
	// @since v0.28
	struct VegetationLayer {
		// The surface mask it grows on. Empty grows on the generated ground of
		// `Workspace.Terrain`.
		core::Name Mask;
		// A built-in biome's name. Empty is Temperate Forest.
		core::Name Biome;
		// Species by name, separated by commas, in place of the biome's.
		std::string Species;
		// How much of the biome's wood gives its place to species of its own, 0 to 1, and how far those may
		// be from what Earth has, 0 to 1. They come from the planet's `Seed`, on flat ground from the
		// layer's: `InventSpecies`. Only these two numbers are saved and sent.
		//@{
		float Invented = 0.0f;
		float Strangeness = 0.0f;
		//@}
		int32_t Seed = 1;
		// 1 is the density the species were made for; more moves plants closer.
		float Density = 1.0f;

		// How far trees and shrubs, and ground cover, are grown from a viewer.
		//@{
		float ViewDistance = 180.0f;
		float GroundDistance = 56.0f;
		//@}
		// How far the trees of the canopy are grown, when that is further than
		// `ViewDistance`. Shrubs, cover and trunks stay near. Zero ends the trees with the
		// shrubs, the small ones at half of it, which leaves a hill bare to whoever steps back.
		float FarDistance = 1000.0f;
		// Scales the distances at which coarser meshes take over.
		float DetailScale = 1.0f;
		// How much light a plant's leaves stop, 0 to 1. See `FoliageSpecies`.
		float CrownShade = 0.0f;

		// The climate, as `ClimateSettings` names it.
		//@{
		float Temperature = 14.0f;
		float TemperatureVariation = 7.0f;
		float Moisture = 0.55f;
		float MoistureVariation = 0.3f;
		float Fertility = 0.55f;
		float FertilityVariation = 0.3f;
		float ClimateScale = 220.0f;
		float LapseRate = 0.65f;
		float WaterLevel = -10000.0f;
		//@}

		// 0 spring, 0.25 summer, 0.5 autumn, 0.75 winter.
		float Season = 0.25f;
		// How far the world's wind moves it. 1 is what a species is made for.
		float Wind = 1.0f;
		// Whether grass, ferns, flowers and shrubs give way to characters, and how far, 0 to 1.
		//@{
		bool Bend = true;
		float BendStrength = 1.0f;
		//@}
		// Seconds a way through them can still be seen. Zero has them stand up again at once.
		float TrailSeconds = 0.0f;

		// The ground cover's colours at the corners of the climate.
		//@{
		core::Color3 LushColour = GroundPalette{}.Lush;
		core::Color3 DryColour = GroundPalette{}.Dry;
		core::Color3 MossColour = GroundPalette{}.Moss;
		core::Color3 ColdColour = GroundPalette{}.Cold;
		//@}

		// Whether trunks stop characters and rays.
		bool Collide = true;
		bool Enabled = true;

		bool operator==(const VegetationLayer &) const = default;
	};

	// One place plants were taken from.
	struct VegetationClearing {
		core::Vector3 Centre;
		float Radius = 0.0f;

		bool operator==(const VegetationClearing &) const = default;
	};

	// The most clearings one layer remembers.
	inline constexpr size_t MAXIMUM_CLEARINGS = 1024;
	// The widest one clearing may be.
	inline constexpr float MAXIMUM_CLEARING_RADIUS = 256.0f;
	// The longest text `ReadClearingText` looks at.
	inline constexpr size_t MAXIMUM_CLEARING_TEXT = 128 * 1024;

	// Where a layer's plants were removed: harvested, burnt or bulldozed. Apart
	// from the layer, so taking a flower does not send the whole recipe again.
	//
	// @since v0.28
	struct VegetationClearings {
		std::vector<VegetationClearing> Spheres;

		bool operator==(const VegetationClearings &) const = default;
	};

	// A species recipe held by the world, by its instance's name.
	//
	// @since v0.28
	struct VegetationSpecies {
		// JSON, as `ReadSpecies` takes it. Fields it leaves out come from the
		// built-in species of the same name, or from the defaults.
		std::string Recipe;
	};

	// Registers this module's components, once.
	void RegisterVegetationComponents();
	// Registers `VegetationLayer`, `VegetationSpecies` and the runtime classes,
	// and the components they need. Idempotent.
	void RegisterVegetationClasses();

	ecs::ClassId VegetationLayerClass();
	ecs::ClassId VegetationSpeciesClass();

	// Puts every number of a layer in the range its property has, and its default in
	// the place of one that is no number. A row from a file or a peer is held to it.
	void ClampLayer(VegetationLayer &layer);

	// The settings `PlacePlants` takes, with every number in its range.
	PlacementSettings PlacementOf(const VegetationLayer &layer);

	// The recipe a name means in this world: a `VegetationSpecies` instance of
	// that name, over the built-in one or one that a layer invents. A held recipe that does not parse is
	// reported once and the one under it is used.
	//
	// @param out     Filled on success.
	// @param problem Why a held recipe was refused, when not null.
	// @return False when the name means nothing.
	bool FindSpecies(
		const ecs::Store &store, std::string_view name, SpeciesRecipe &out, std::string *problem = nullptr
	);

	// The `VegetationSpecies` instance of that name, or null. The lowest entity
	// wins, so two of one name mean the same thing everywhere it is asked.
	ecs::Entity SpeciesInstance(const ecs::Store &store, std::string_view name);

	// Every species name the world knows: built in, held by an instance, and invented by a layer.
	std::vector<std::string> SpeciesNames(const ecs::Store &store);

	// Stores a recipe in the world under its own name, under `ReplicatedStorage`.
	// An instance of that name is overwritten.
	//
	// @param playersOwn Whether a new instance is one player's alone.
	// @return The instance, or null when the world has no place for it.
	ecs::Entity StoreSpecies(ecs::Store &store, const SpeciesRecipe &recipe, bool playersOwn = false);

	// The recipes a layer grows, in a fixed order, at most
	// `MAXIMUM_LAYER_SPECIES`. Names that mean nothing are skipped. An invented one stands where the one was
	// whose place it has, so there are as many as the biome has.
	std::vector<SpeciesRecipe> SpeciesOfLayer(const ecs::Store &store, const VegetationLayer &layer);

	// What `VegetationLayer::Biome` says for every biome of a planet at once.
	inline constexpr std::string_view EVERY_BIOME = "Planet";

	// Stands in `PlanetSpecies::Biomes` for a species that is not on that planet.
	inline constexpr uint32_t NO_BIOME = uint32_t{1} << 31;
	// The row of a planet in `PlanetSpecies::Biomes`, of so many species.
	inline std::span<const uint32_t> BiomesOn(std::span<const uint32_t> rows, size_t species, size_t planet) {
		return rows.size() <= species ? rows : rows.subspan(planet * species, species);
	}

	// The recipes a layer grows on round ground.
	struct PlanetSpecies {
		std::vector<SpeciesRecipe> Recipes;
		// For each, the biomes it belongs to, a bit for each `scene::PlanetBiome`. It grows by its
		// share of them. One with none grows wherever its own climate is. With invented species there is
		// one such row after another for each planet, and else one for them all.
		std::vector<uint32_t> Biomes;

		// The row of a planet.
		std::span<const uint32_t> On(size_t planet) const {
			return BiomesOn(Biomes, Recipes.size(), planet);
		}
	};
	// A layer of one biome grows it only where the planet has it, and one of `EVERY_BIOME` grows all
	// of them. Then `VegetationLayer::Species` may name the species of some:
	// `Savanna: Acacia, Sedge; Desert: Agave`. A plain list grows wherever each species likes it.
	//
	// There is no limit to them, since a place has but a few biomes. `MAXIMUM_LAYER_SPECIES` holds
	// for each biome.
	//
	// @param seeds `TerrainPlanet::Seed` of each planet of the world, in the order of `scene::PlanetsOf`.
	//              Without them nothing is invented.
	PlanetSpecies PlanetSpeciesOf(
		const ecs::Store &store, const VegetationLayer &layer, std::span<const uint32_t> seeds = {}
	);

	// Splits a layer's comma separated names, trimmed, without repeats: the first
	// `MAXIMUM_LAYER_SPECIES` of them, which are all it grows.
	std::vector<std::string> SplitSpecies(std::string_view text);

	// Removes the plants whose roots are within `radius` of `centre`.
	//
	// A clearing inside one already there is dropped, and one that covers others
	// replaces them.
	//
	// @return False when the layer is not one, the sphere is not finite or empty,
	//         or the layer already remembers `MAXIMUM_CLEARINGS`.
	bool ClearVegetation(ecs::Store &store, ecs::Entity layer, const core::Vector3 &centre, float radius);

	// Lets everything grow back.
	//
	// @return How many clearings were forgotten.
	size_t RestoreVegetation(ecs::Store &store, ecs::Entity layer);

	// Clearings as text, `[[x,y,z,radius],...]`: how a saved document, a clone and
	// an undo record carry them.
	std::string WriteClearingText(const VegetationClearings &clearings);

	// Reads that back.
	//
	// @return False, changing nothing, for text that is not such a list, holds a
	//         number `ClearVegetation` refuses or more than `MAXIMUM_CLEARINGS`.
	bool ReadClearingText(std::string_view text, VegetationClearings &out);

	// Whether a root position was cleared.
	bool IsCleared(const VegetationClearings &clearings, const core::Vector3 &position);
}
