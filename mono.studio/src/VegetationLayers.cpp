#include "VegetationLayers.hpp"

#include "RecordedWrite.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/vegetation/Biomes.hpp>
#include <engine/vegetation/Colour.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <studio/Commands.hpp>
#include <tuple>

namespace studio {
	namespace {
		using engine::core::Color3;
		using engine::core::Name;
		using engine::ecs::Entity;
		using engine::ecs::NULL_ENTITY;
		using engine::ecs::Store;
		using engine::vegetation::SpeciesRecipe;
		using engine::vegetation::VegetationLayer;
		using engine::world::WorldId;

		engine::game::PropertyValue TextValue(std::string text) {
			engine::game::PropertyValue value;
			value.Type = engine::ecs::PropertyType::String;
			value.String = std::move(text);
			return value;
		}

		// Dark to light through hues that keep apart for colour-blind eyes.
		Color3 Ramp(ClimateMap map, float share) {
			using Stops = std::array<Color3, 4>;
			static const Stops WARMTH{
				Color3::FromRGB(24, 44, 92),
				Color3::FromRGB(92, 140, 168),
				Color3::FromRGB(222, 196, 132),
				Color3::FromRGB(196, 78, 44)
			};
			static const Stops WET{
				Color3::FromRGB(120, 92, 58),
				Color3::FromRGB(190, 178, 128),
				Color3::FromRGB(92, 156, 150),
				Color3::FromRGB(24, 74, 122)
			};
			static const Stops SOIL{
				Color3::FromRGB(150, 146, 140),
				Color3::FromRGB(168, 140, 98),
				Color3::FromRGB(112, 90, 48),
				Color3::FromRGB(44, 62, 28)
			};
			const Stops &stops = map == ClimateMap::Temperature ? WARMTH
								 : map == ClimateMap::Moisture	? WET
																: SOIL;
			const float at = std::clamp(share, 0.0f, 1.0f) * 3.0f;
			const auto below = std::min<size_t>(static_cast<size_t>(at), 2);
			return engine::vegetation::MixPerceptual(
				stops[below], stops[below + 1], at - static_cast<float>(below)
			);
		}
	}

	std::vector<VegetationLayerRow> VegetationLayersOf(Store &store) {
		std::vector<VegetationLayerRow> rows;
		store.Each<const VegetationLayer>([&](Entity entity, const VegetationLayer &layer) {
			const auto *cleared = store.Get<engine::vegetation::VegetationClearings>(entity);
			rows.push_back(
				{entity,
				 std::string(store.InstanceNameOf(entity).Text()),
				 layer,
				 engine::vegetation::StatsOf(store, entity),
				 cleared != nullptr ? cleared->Spheres.size() : 0}
			);
		});
		std::ranges::sort(rows, [](const VegetationLayerRow &left, const VegetationLayerRow &right) {
			return std::tie(left.Name, left.Entity.Id) < std::tie(right.Name, right.Entity.Id);
		});
		return rows;
	}

	Entity CreateVegetationLayer(Store &store, WorldId world, CommandLog &commands, Name mask) {
		const Entity workspace = engine::scene::WorkspaceOf(store);
		if (workspace == NULL_ENTITY) return NULL_ENTITY;
		const Entity layer =
			store.CreateInstance(engine::vegetation::VegetationLayerClass(), "VegetationLayer");
		if (layer == NULL_ENTITY) return NULL_ENTITY;
		VegetationLayer values;
		values.Mask = mask;
		store.Set(layer, values);
		if (!store.SetParent(layer, workspace)) {
			store.DestroyInstance(layer);
			return NULL_ENTITY;
		}
		commands.RecordCreate(store, world, layer, "Create vegetation layer");
		return layer;
	}

	std::vector<std::string> SpeciesNamesOf(const Store &store, const VegetationLayer &layer) {
		std::vector<std::string> names;
		for (SpeciesRecipe &recipe : engine::vegetation::SpeciesOfLayer(store, layer))
			names.push_back(std::move(recipe.Name));
		return names;
	}

	bool SetLayerSpecies(
		Store &store, WorldId world, Entity layer, CommandLog &commands, std::span<const std::string> names
	) {
		const VegetationLayer *held = store.Get<VegetationLayer>(layer);
		if (held == nullptr) return false;
		VegetationLayer biome = *held;
		biome.Species.clear();
		std::string text;
		if (!std::ranges::equal(names, SpeciesNamesOf(store, biome)))
			for (const std::string &name : names)
				text += (text.empty() ? "" : ", ") + name;
		return WriteRecorded(
			store, world, layer, "Species", TextValue(std::move(text)), "Change a layer's species", commands
		);
	}

	bool EditSpecies(Store &store, WorldId world, CommandLog &commands, const SpeciesRecipe &recipe) {
		const Entity held = engine::vegetation::SpeciesInstance(store, recipe.Name);
		if (held != NULL_ENTITY)
			return WriteRecorded(
				store,
				world,
				held,
				"Recipe",
				TextValue(engine::vegetation::WriteSpecies(recipe)),
				"Edit a plant species",
				commands
			);
		const Entity made = engine::vegetation::StoreSpecies(store, recipe);
		if (made == NULL_ENTITY) return false;
		commands.RecordCreate(store, world, made, "Edit a plant species");
		return true;
	}

	bool ResetSpecies(Store &store, WorldId world, CommandLog &commands, std::string_view name) {
		const Entity held = engine::vegetation::SpeciesInstance(store, name);
		if (held == NULL_ENTITY) return false;
		commands.RecordDestroy(store, world, held, "Reset a plant species");
		return store.DestroyAuthored(held);
	}

	std::string FreeSpeciesName(const Store &store, std::string_view name) {
		const std::vector<std::string> taken = engine::vegetation::SpeciesNames(store);
		// Room for the number, so the name stays one a species may have.
		const std::string base(name.substr(0, engine::vegetation::MAXIMUM_SPECIES_NAME - 8));
		std::string free = base;
		for (int number = 2; std::ranges::find(taken, free) != taken.end(); number++)
			free = base + " " + std::to_string(number);
		return free;
	}

	bool RestoreCleared(Store &store, WorldId world, Entity layer, CommandLog &commands) {
		const auto *held = store.Get<engine::vegetation::VegetationClearings>(layer);
		if (held == nullptr || held->Spheres.empty()) return false;
		std::vector<std::byte> before = ComponentBytes(*held);
		(void)engine::vegetation::RestoreVegetation(store, layer);
		commands.RecordComponent(
			world,
			layer,
			Name("vegetation.VegetationClearings"),
			std::move(before),
			ComponentBytes(engine::vegetation::VegetationClearings{}),
			"Grow back what was cleared"
		);
		return true;
	}

	const char *Describe(ClimateMap map) {
		switch (map) {
		case ClimateMap::Temperature:
			return "Temperature";
		case ClimateMap::Moisture:
			return "Moisture";
		case ClimateMap::Fertility:
			return "Fertility";
		case ClimateMap::GroundColour:
			return "Ground colour";
		}
		return "";
	}

	ClimatePicture DrawClimate(
		const VegetationLayer &layer,
		ClimateMap map,
		const engine::world::WorldPoint &centre,
		float extent,
		uint32_t side
	) {
		const engine::vegetation::PlacementSettings settings = engine::vegetation::PlacementOf(layer);
		ClimatePicture picture;
		picture.Texture.Width = side;
		picture.Texture.Height = side;
		picture.Texture.Pixels.resize(size_t(side) * side * 4);
		std::vector<Color3> colours(size_t(side) * side);
		std::vector<float> values(colours.size());
		const double step = double(extent) / side;
		for (uint32_t row = 0; row < side; row++)
			for (uint32_t column = 0; column < side; column++) {
				const engine::world::WorldPoint place{
					centre.X + (column + 0.5) * step - extent * 0.5,
					centre.Y,
					centre.Z + (row + 0.5) * step - extent * 0.5
				};
				const auto climate =
					engine::vegetation::SampleClimate(settings.Climate, place, {0.0f, 1.0f, 0.0f});
				const size_t at = size_t(row) * side + column;
				if (map == ClimateMap::GroundColour)
					colours[at] = engine::vegetation::GroundColour(
						settings.Palette, climate, 1.0f, place, settings.Seed
					);
				values[at] = map == ClimateMap::Temperature ? climate.Temperature
							 : map == ClimateMap::Moisture	? climate.Moisture
							 : map == ClimateMap::Fertility ? climate.Fertility
															: 0.0f;
			}
		if (map != ClimateMap::GroundColour && !values.empty()) {
			const auto [low, high] = std::ranges::minmax(values);
			picture.Low = low;
			picture.High = high;
			// A climate with no variation is one colour, not noise in the last bit.
			const float range = std::max(high - low, 1e-3f);
			for (size_t at = 0; at < values.size(); at++)
				colours[at] = Ramp(map, (values[at] - low) / range);
		}
		for (size_t at = 0; at < colours.size(); at++) {
			const Color3 shown = engine::vegetation::EncodedColour(colours[at]);
			const auto byte = [](float channel) {
				return static_cast<std::byte>(std::lround(channel * 255.0f));
			};
			picture.Texture.Pixels[at * 4] = byte(shown.R);
			picture.Texture.Pixels[at * 4 + 1] = byte(shown.G);
			picture.Texture.Pixels[at * 4 + 2] = byte(shown.B);
			picture.Texture.Pixels[at * 4 + 3] = std::byte{255};
		}
		return picture;
	}
}
