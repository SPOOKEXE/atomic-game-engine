#include "OwnInstances.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/math/Noise.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/planets/PlanetBiomes.hpp>
#include <engine/vegetation/Biomes.hpp>
#include <engine/vegetation/Layer.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <nlohmann/json.hpp>

namespace engine::vegetation {

	namespace {
		using core::Vector3;

		template <class Visit> void EachSpecies(const ecs::Store &store, Visit visit) {
			// The walk hands out const rows only.
			const_cast<ecs::Store &>(store).Each<const VegetationSpecies>(visit);
		}

		std::string_view Trim(std::string_view text) {
			while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
				text.remove_prefix(1);
			while (!text.empty() && (text.back() == ' ' || text.back() == '\t'))
				text.remove_suffix(1);
			return text;
		}

		bool Usable(const VegetationClearing &clearing) {
			return std::isfinite(clearing.Centre.X) && std::isfinite(clearing.Centre.Y) &&
				   std::isfinite(clearing.Centre.Z) && clearing.Radius > 0.0f &&
				   clearing.Radius <= MAXIMUM_CLEARING_RADIUS;
		}
	}

	PlacementSettings PlacementOf(const VegetationLayer &layer) {
		PlacementSettings settings;
		settings.Seed = core::math::noise::Mix(static_cast<uint32_t>(layer.Seed));
		settings.Density = std::isfinite(layer.Density) ? std::clamp(layer.Density, 0.0f, 4.0f) : 1.0f;
		settings.Season = std::isfinite(layer.Season) ? layer.Season - std::floor(layer.Season) : 0.25f;
		settings.Climate = {
			.Seed = settings.Seed,
			.Temperature = layer.Temperature,
			.TemperatureVariation = layer.TemperatureVariation,
			.Moisture = layer.Moisture,
			.MoistureVariation = layer.MoistureVariation,
			.Fertility = layer.Fertility,
			.FertilityVariation = layer.FertilityVariation,
			.Scale = layer.ClimateScale,
			.LapseRate = layer.LapseRate,
			.WaterLevel = layer.WaterLevel,
		};
		ClampClimate(settings.Climate);
		settings.Palette = {layer.LushColour, layer.DryColour, layer.MossColour, layer.ColdColour};
		return settings;
	}

	ecs::Entity SpeciesInstance(const ecs::Store &store, std::string_view name) {
		ecs::Entity found = ecs::NULL_ENTITY;
		EachSpecies(store, [&](ecs::Entity entity, const VegetationSpecies &) {
			if (store.InstanceNameOf(entity).Text() == name &&
				(found == ecs::NULL_ENTITY || entity.Id < found.Id))
				found = entity;
		});
		return found;
	}

	bool
	FindSpecies(const ecs::Store &store, std::string_view name, SpeciesRecipe &out, std::string *problem) {
		if (problem != nullptr) problem->clear();
		const SpeciesRecipe *built = FindBuiltInSpecies(name);
		const ecs::Entity held = SpeciesInstance(store, name);
		if (held == ecs::NULL_ENTITY) {
			if (built == nullptr) return false;
			out = *built;
			return true;
		}
		SpeciesRecipe recipe = built != nullptr ? *built : SpeciesRecipe{};
		const std::string wrong = ReadSpecies(store.Get<VegetationSpecies>(held)->Recipe, recipe);
		if (!wrong.empty()) {
			if (problem != nullptr) *problem = wrong;
			if (built == nullptr) return false;
			recipe = *built;
		}
		// The instance's name is the species' name, whatever the text says.
		recipe.Name = std::string(name);
		out = std::move(recipe);
		return true;
	}

	std::vector<std::string> SpeciesNames(const ecs::Store &store) {
		std::vector<std::string> names;
		for (const SpeciesRecipe &recipe : BuiltInSpecies())
			names.push_back(recipe.Name);
		EachSpecies(store, [&](ecs::Entity entity, const VegetationSpecies &) {
			const std::string_view name = store.InstanceNameOf(entity).Text();
			if (IsSpeciesName(name)) names.emplace_back(name);
		});
		std::ranges::sort(names);
		names.erase(std::unique(names.begin(), names.end()), names.end());
		return names;
	}

	ecs::Entity StoreSpecies(ecs::Store &store, const SpeciesRecipe &recipe, bool playersOwn) {
		if (!IsSpeciesName(recipe.Name)) return ecs::NULL_ENTITY;
		ecs::Entity held = SpeciesInstance(store, recipe.Name);
		if (held == ecs::NULL_ENTITY) {
			const ecs::Entity storage =
				scene::ServiceOf(store, ecs::Classes::Find(core::Name("ReplicatedStorage")));
			if (storage == ecs::NULL_ENTITY) return ecs::NULL_ENTITY;
			held = MakeFor(store, playersOwn, VegetationSpeciesClass(), recipe.Name);
			if (held == ecs::NULL_ENTITY) return held;
			store.SetParent(held, storage);
		}
		std::string text = WriteSpecies(recipe);
		if (const auto *now = store.Get<VegetationSpecies>(held); now != nullptr && now->Recipe == text)
			return held;
		store.Set(held, VegetationSpecies{std::move(text)});
		return held;
	}

	std::vector<std::string> SplitSpecies(std::string_view text) {
		std::vector<std::string> names;
		while (!text.empty() && names.size() < MAXIMUM_LAYER_SPECIES) {
			const size_t comma = text.find(',');
			const std::string_view name = Trim(text.substr(0, comma));
			if (!name.empty() && std::ranges::find(names, name) == names.end()) names.emplace_back(name);
			if (comma == std::string_view::npos) break;
			text.remove_prefix(comma + 1);
		}
		return names;
	}

	std::vector<SpeciesRecipe> SpeciesOfLayer(const ecs::Store &store, const VegetationLayer &layer) {
		std::vector<std::string> names = SplitSpecies(layer.Species);
		if (names.empty()) {
			const Biome *biome = FindBiome(layer.Biome.IsValid() ? layer.Biome.Text() : "Temperate Forest");
			if (biome != nullptr) names.assign(biome->Species.begin(), biome->Species.end());
		}
		std::vector<SpeciesRecipe> species;
		species.reserve(names.size());
		for (const std::string &name : names) {
			SpeciesRecipe recipe;
			if (FindSpecies(store, name, recipe)) species.push_back(std::move(recipe));
		}
		return species;
	}

	PlanetSpecies PlanetSpeciesOf(const ecs::Store &store, const VegetationLayer &layer) {
		// By biome, and in the end those of a plain list, which belong to none.
		std::array<std::vector<std::string>, scene::PLANET_BIOMES + 1> names;
		const std::string_view called = layer.Biome.IsValid() ? layer.Biome.Text() : "Temperate Forest";
		const bool every = called == EVERY_BIOME;
		const std::string_view given = Trim(layer.Species);
		if (every || given.empty())
			for (size_t index = 0; index < scene::PLANET_BIOMES; ++index) {
				const std::string_view name = scene::PlanetBiomeTable()[index].Name;
				const Biome *biome = every || name == called ? FindBiome(name) : nullptr;
				if (biome != nullptr) names[index].assign(biome->Planet.begin(), biome->Planet.end());
			}
		std::string_view text = given;
		while (!text.empty()) {
			const size_t end = std::min(text.find(';'), text.size());
			const std::string_view part = text.substr(0, end);
			text.remove_prefix(std::min(end + 1, text.size()));
			const size_t colon = part.find(':');
			const size_t biome = colon == std::string_view::npos
									 ? scene::PLANET_BIOMES
									 : scene::FindPlanetBiome(Trim(part.substr(0, colon)));
			names[biome] = SplitSpecies(biome == scene::PLANET_BIOMES ? part : part.substr(colon + 1));
		}
		PlanetSpecies species;
		std::map<std::string, size_t> known;
		for (size_t index = 0; index < names.size(); ++index)
			for (const std::string &name : names[index]) {
				const auto [held, fresh] = known.try_emplace(name, species.Recipes.size());
				if (fresh) {
					SpeciesRecipe recipe;
					if (!FindSpecies(store, name, recipe)) {
						known.erase(held);
						continue;
					}
					species.Recipes.push_back(std::move(recipe));
					species.Biomes.push_back(0);
				}
				if (index < scene::PLANET_BIOMES) species.Biomes[held->second] |= uint32_t{1} << index;
			}
		return species;
	}

	bool ClearVegetation(ecs::Store &store, ecs::Entity layer, const Vector3 &centre, float radius) {
		if (!store.Has<VegetationLayer>(layer)) return false;
		const bool finite = std::isfinite(centre.X) && std::isfinite(centre.Y) && std::isfinite(centre.Z);
		if (!finite || !(radius > 0.0f) || !std::isfinite(radius)) return false;
		radius = std::min(radius, MAXIMUM_CLEARING_RADIUS);
		const VegetationClearings *held = store.Get<VegetationClearings>(layer);
		VegetationClearings next = held != nullptr ? *held : VegetationClearings{};
		const auto inside = [](const VegetationClearing &inner, const VegetationClearing &outer) {
			return (inner.Centre - outer.Centre).Magnitude() + inner.Radius <= outer.Radius;
		};
		const VegetationClearing clearing{centre, radius};
		if (std::ranges::any_of(next.Spheres, [&](const auto &other) { return inside(clearing, other); }))
			return true;
		std::erase_if(next.Spheres, [&](const auto &other) { return inside(other, clearing); });
		if (next.Spheres.size() >= MAXIMUM_CLEARINGS) {
			ENGINE_WARN(
				"a vegetation layer holds {} clearings, which is all it can remember", MAXIMUM_CLEARINGS
			);
			return false;
		}
		next.Spheres.push_back(clearing);
		store.Set(layer, std::move(next));
		return true;
	}

	size_t RestoreVegetation(ecs::Store &store, ecs::Entity layer) {
		const VegetationClearings *held = store.Get<VegetationClearings>(layer);
		if (held == nullptr || held->Spheres.empty()) return 0;
		const size_t forgotten = held->Spheres.size();
		store.Set(layer, VegetationClearings{});
		return forgotten;
	}

	std::string WriteClearingText(const VegetationClearings &clearings) {
		nlohmann::json rows = nlohmann::json::array();
		for (const VegetationClearing &clearing : clearings.Spheres)
			rows.push_back({clearing.Centre.X, clearing.Centre.Y, clearing.Centre.Z, clearing.Radius});
		return rows.dump();
	}

	bool ReadClearingText(std::string_view text, VegetationClearings &out) {
		if (text.size() > MAXIMUM_CLEARING_TEXT) return false;
		const nlohmann::json rows = nlohmann::json::parse(text, nullptr, false);
		if (!rows.is_array() || rows.size() > MAXIMUM_CLEARINGS) return false;
		VegetationClearings read;
		for (const nlohmann::json &row : rows) {
			if (!row.is_array() || row.size() != 4) return false;
			std::array<float, 4> numbers{};
			for (size_t index = 0; index < numbers.size(); ++index) {
				if (!row[index].is_number()) return false;
				numbers[index] = static_cast<float>(row[index].get<double>());
			}
			const VegetationClearing clearing{{numbers[0], numbers[1], numbers[2]}, numbers[3]};
			if (!Usable(clearing)) return false;
			read.Spheres.push_back(clearing);
		}
		out = std::move(read);
		return true;
	}

	bool IsCleared(const VegetationClearings &clearings, const Vector3 &position) {
		return std::ranges::any_of(clearings.Spheres, [&](const VegetationClearing &clearing) {
			return (position - clearing.Centre).MagnitudeSquared() <= clearing.Radius * clearing.Radius;
		});
	}
}
