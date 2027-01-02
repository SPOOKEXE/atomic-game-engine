#pragma once

// What the Vegetation panel reads from a world and changes in it.
//
// Every edit is called inside `Universe::Enter` while a Studio recording is open,
// and records itself, so undo puts the world back exactly.

#include <engine/assets/Texture.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/vegetation/Layer.hpp>
#include <engine/vegetation/Streaming.hpp>
#include <engine/world/World.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace studio {
	class CommandLog;

	struct VegetationLayerRow {
		engine::ecs::Entity Entity;
		std::string Name;
		engine::vegetation::VegetationLayer Layer;
		engine::vegetation::VegetationStats Stats;
		size_t Cleared = 0;
	};

	// Every `VegetationLayer` of the world, by name.
	std::vector<VegetationLayerRow> VegetationLayersOf(engine::ecs::Store &store);

	// Creates a layer under `Workspace` that grows on `mask`.
	//
	// @return Null when the world has no workspace.
	engine::ecs::Entity CreateVegetationLayer(
		engine::ecs::Store &store, engine::world::WorldId world, CommandLog &commands, engine::core::Name mask
	);

	// The names of the species a layer grows, in its order.
	std::vector<std::string>
	SpeciesNamesOf(const engine::ecs::Store &store, const engine::vegetation::VegetationLayer &layer);

	// Makes a layer grow exactly these species. An empty list, or the biome's own,
	// goes back to the biome.
	bool SetLayerSpecies(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		engine::ecs::Entity layer,
		CommandLog &commands,
		std::span<const std::string> names
	);

	// Stores a recipe under its name, for every layer that grows it.
	bool EditSpecies(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		CommandLog &commands,
		const engine::vegetation::SpeciesRecipe &recipe
	);

	// Forgets the world's recipe of that name, which leaves the built-in one.
	bool ResetSpecies(
		engine::ecs::Store &store, engine::world::WorldId world, CommandLog &commands, std::string_view name
	);

	// A name no species of the world has: `name`, or `name` with a number.
	std::string FreeSpeciesName(const engine::ecs::Store &store, std::string_view name);

	// Lets everything a layer lost grow back.
	bool RestoreCleared(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		engine::ecs::Entity layer,
		CommandLog &commands
	);

	// What a climate picture shows.
	enum class ClimateMap : uint8_t { Temperature, Moisture, Fertility, GroundColour };
	inline constexpr size_t CLIMATE_MAPS = 4;
	const char *Describe(ClimateMap map);

	// A layer's climate seen from above, as if the ground were level at
	// `centre.Y`. North is up.
	struct ClimatePicture {
		engine::assets::TextureData Texture;
		// The smallest and largest value in the picture. Zero for the ground colour.
		float Low = 0.0f;
		float High = 0.0f;
	};

	// @param extent Metres from one side of the picture to the other.
	// @param side   Pixels on each side.
	ClimatePicture DrawClimate(
		const engine::vegetation::VegetationLayer &layer,
		ClimateMap map,
		const engine::world::WorldPoint &centre,
		float extent,
		uint32_t side
	);
}
