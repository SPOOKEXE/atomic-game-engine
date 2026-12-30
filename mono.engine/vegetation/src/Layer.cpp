#include "OwnInstances.hpp"
#include "RoundPlacement.hpp"
#include "Seeds.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/math/Noise.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/planets/PlanetBiomes.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/vegetation/Biomes.hpp>
#include <engine/vegetation/Invented.hpp>
#include <engine/vegetation/Layer.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <nlohmann/json.hpp>
#include <numeric>
#include <optional>

namespace engine::vegetation {

	namespace {
		using core::Vector3;

		constexpr uint64_t LEAVERS = 0x4c45415645;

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

		// A recipe with what an instance of its name says over it.
		//
		// @param problem Why that was refused, when not null.
		SpeciesRecipe Held(const ecs::Store &store, SpeciesRecipe recipe, std::string *problem = nullptr) {
			const ecs::Entity held = SpeciesInstance(store, recipe.Name);
			if (held == ecs::NULL_ENTITY) return recipe;
			SpeciesRecipe read = recipe;
			const std::string wrong = ReadSpecies(store.Get<VegetationSpecies>(held)->Recipe, read);
			if (!wrong.empty()) {
				if (problem != nullptr) *problem = wrong;
				return recipe;
			}
			// The instance's name is the species' name, whatever the text says.
			read.Name = recipe.Name;
			return read;
		}

		// `FindSpecies` for all but what a layer invents.
		bool Known(
			const ecs::Store &store, std::string_view name, SpeciesRecipe &out, std::string *problem = nullptr
		) {
			if (problem != nullptr) problem->clear();
			const SpeciesRecipe *built = FindBuiltInSpecies(name);
			if (built == nullptr && SpeciesInstance(store, name) == ecs::NULL_ENTITY) return false;
			SpeciesRecipe recipe = built != nullptr ? *built : SpeciesRecipe{};
			recipe.Name = std::string(name);
			std::string wrong;
			recipe = Held(store, std::move(recipe), &wrong);
			if (problem != nullptr) *problem = wrong;
			if (!wrong.empty() && built == nullptr) return false;
			out = std::move(recipe);
			return true;
		}

		// An invented species, and the place in a list of the one that leaves for it.
		struct Newcomer {
			size_t Place = 0;
			SpeciesRecipe Recipe;
		};
		// Whom a biome loses to species of its own. Which ones is drawn by lot for each stratum, and one
		// that has left stays away the more are invented. A newcomer is of the same stratum and as common.
		// Grass and moss stay, being the colour of the ground, and so does dead wood.
		//
		// @param grown Which of `species` are the biome's.
		std::vector<Newcomer> InventFor(
			std::span<const SpeciesRecipe> species,
			std::span<const size_t> grown,
			std::string_view biome,
			uint64_t seed,
			const VegetationLayer &layer
		) {
			struct Lot {
				uint64_t Drawn;
				size_t Place;
			};
			std::array<std::vector<Lot>, STRATUM_COUNT> lots;
			std::array<float, STRATUM_COUNT> closest, widest{};
			closest.fill(std::numeric_limits<float>::max());
			for (const SpeciesRecipe &recipe : species) {
				const auto stratum = static_cast<size_t>(recipe.Layer);
				closest[stratum] = std::min(closest[stratum], recipe.Spacing);
				widest[stratum] = std::max(widest[stratum], recipe.Spacing);
			}
			const uint64_t draw = Combine(Combine(seed, LEAVERS), HashText(biome));
			for (const size_t place : grown) {
				const SpeciesRecipe &recipe = species[place];
				const PlantForm form = recipe.Form;
				const bool stays = form == PlantForm::Grass || form == PlantForm::Moss ||
								   form == PlantForm::Log || form == PlantForm::Litter ||
								   (form == PlantForm::Tree && recipe.LeafCount <= 0.0f);
				if (!stays)
					lots[static_cast<size_t>(recipe.Layer)].push_back(
						{Combine(draw, HashText(recipe.Name)), place}
					);
			}
			size_t wanted = 0;
			for (std::vector<Lot> &lot : lots) {
				std::ranges::sort(lot, {}, &Lot::Drawn);
				size_t leave = 0;
				while (leave < lot.size() &&
					   static_cast<float>(leave) + 0.5f < layer.Invented * static_cast<float>(lot.size()))
					++leave;
				lot.resize(leave);
				wanted += leave;
			}
			std::vector<Newcomer> comers;
			std::array<size_t, STRATUM_COUNT> taken{};
			// A stand has all strata, so this ends long before.
			constexpr uint32_t MOST = 256;
			for (uint32_t number = 0; comers.size() < wanted && number < MOST; ++number) {
				std::optional<SpeciesRecipe> made = InventSpecies(seed, biome, number, layer.Strangeness);
				if (!made) break;
				const auto stratum = static_cast<size_t>(made->Layer);
				if (taken[stratum] == lots[stratum].size()) continue;
				const size_t place = lots[stratum][taken[stratum]++].Place;
				const SpeciesRecipe &leaver = species[place];
				made->Abundance = leaver.Abundance;
				// Crown to crown as the one before it stood, or a common tree with the distances of a
				// savanna opens the roof of a rain forest. Nor does a common one become a giant.
				if (leaver.Spread > 0.0f) made->Spacing = leaver.Spacing * made->Spread / leaver.Spread;
				if (leaver.Spacing < GIANT_SPACING)
					made->Spacing = std::min(made->Spacing, GIANT_SPACING - 0.5f);
				// Sites are as far apart as the closest species of all planets asks. No newcomer may move
				// those of a planet it is not on. And each site looks around itself as far as the widest
				// asks: a broad herb in place of a toadstool, which stands thirteen times its width from
				// the next, would have every blade of grass look eleven metres far.
				made->Spacing = std::clamp(made->Spacing, closest[stratum], widest[stratum]);
				comers.push_back({place, std::move(*made)});
			}
			return comers;
		}

		// Calls `visit` with the recipe of every species that a layer of the world invents.
		template <class Visit> void EachInvented(const ecs::Store &store, Visit visit) {
			std::vector<uint32_t> seeds;
			const scene::PlanetSet planets = scene::PlanetsOf(store);
			for (const scene::PlanetSet::Body &body : planets.All())
				seeds.push_back(body.Planet.Seed);
			// The walk hands out const rows only.
			const_cast<ecs::Store &>(store).Each<const VegetationLayer>([&](ecs::Entity,
																			const VegetationLayer &layer) {
				if (!(layer.Invented > 0.0f)) return;
				const bool round = !seeds.empty() && !layer.Mask.IsValid();
				std::vector<SpeciesRecipe> species =
					round ? PlanetSpeciesOf(store, layer, seeds).Recipes : SpeciesOfLayer(store, layer);
				for (SpeciesRecipe &recipe : species)
					if (FindBuiltInSpecies(recipe.Name) == nullptr) visit(recipe);
			});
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
		if (Known(store, name, out, problem)) return true;
		bool found = false;
		EachInvented(store, [&](SpeciesRecipe &recipe) {
			if (!found && recipe.Name == name) {
				out = std::move(recipe);
				found = true;
			}
		});
		return found;
	}

	std::vector<std::string> SpeciesNames(const ecs::Store &store) {
		std::vector<std::string> names;
		for (const SpeciesRecipe &recipe : BuiltInSpecies())
			names.push_back(recipe.Name);
		EachSpecies(store, [&](ecs::Entity entity, const VegetationSpecies &) {
			const std::string_view name = store.InstanceNameOf(entity).Text();
			if (IsSpeciesName(name)) names.emplace_back(name);
		});
		EachInvented(store, [&](SpeciesRecipe &recipe) { names.push_back(std::move(recipe.Name)); });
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
		const Biome *biome = nullptr;
		if (names.empty()) {
			biome = FindBiome(layer.Biome.IsValid() ? layer.Biome.Text() : "Temperate Forest");
			if (biome != nullptr) names.assign(biome->Species.begin(), biome->Species.end());
		}
		std::vector<SpeciesRecipe> species;
		species.reserve(names.size());
		for (const std::string &name : names) {
			SpeciesRecipe recipe;
			if (Known(store, name, recipe)) species.push_back(std::move(recipe));
		}
		if (biome == nullptr || !(layer.Invented > 0.0f)) return species;
		std::vector<size_t> all(species.size());
		std::iota(all.begin(), all.end(), size_t{0});
		for (Newcomer &comer : InventFor(species, all, biome->Name, static_cast<uint32_t>(layer.Seed), layer))
			species[comer.Place] = Held(store, std::move(comer.Recipe));
		return species;
	}

	PlanetSpecies
	PlanetSpeciesOf(const ecs::Store &store, const VegetationLayer &layer, std::span<const uint32_t> seeds) {
		// By biome, and in the end those of a plain list, which belong to none.
		std::array<std::vector<std::string>, scene::PLANET_BIOMES + 1> names;
		// Biomes whose list is the built-in one. Whoever names species wants those.
		uint32_t builtIn = 0;
		const std::string_view called = layer.Biome.IsValid() ? layer.Biome.Text() : "Temperate Forest";
		const bool every = called == EVERY_BIOME;
		const std::string_view given = Trim(layer.Species);
		if (every || given.empty())
			for (size_t index = 0; index < scene::PLANET_BIOMES; ++index) {
				const std::string_view name = scene::PlanetBiomeTable()[index].Name;
				const Biome *biome = every || name == called ? FindBiome(name) : nullptr;
				if (biome == nullptr) continue;
				names[index].assign(biome->Planet.begin(), biome->Planet.end());
				builtIn |= uint32_t{1} << index;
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
			builtIn &= ~(uint32_t{1} << biome);
		}
		PlanetSpecies species;
		std::map<std::string, size_t, std::less<>> known;
		std::array<std::vector<size_t>, scene::PLANET_BIOMES> grown;
		for (size_t index = 0; index < names.size(); ++index)
			for (const std::string &name : names[index]) {
				const auto [held, fresh] = known.try_emplace(name, species.Recipes.size());
				if (fresh) {
					SpeciesRecipe recipe;
					if (!Known(store, name, recipe)) {
						known.erase(held);
						continue;
					}
					species.Recipes.push_back(std::move(recipe));
					species.Biomes.push_back(0);
				}
				if (index >= scene::PLANET_BIOMES) continue;
				species.Biomes[held->second] |= uint32_t{1} << index;
				grown[index].push_back(held->second);
			}
		if (builtIn == 0 || seeds.empty() || !(layer.Invented > 0.0f)) return species;

		// The built-in ones come first, on no planet or on all, so what is said of one planet never
		// hangs on how many others there are.
		const size_t natives = species.Recipes.size();
		std::vector<std::vector<uint32_t>> rows(seeds.size(), species.Biomes);
		for (size_t planet = 0; planet < seeds.size(); ++planet) {
			const size_t twin = static_cast<size_t>(std::ranges::find(seeds, seeds[planet]) - seeds.begin());
			if (twin != planet) {
				rows[planet] = rows[twin];
				continue;
			}
			for (size_t biome = 0; biome < scene::PLANET_BIOMES; ++biome) {
				if ((builtIn >> biome & 1) == 0) continue;
				for (Newcomer &comer : InventFor(
						 species.Recipes,
						 grown[biome],
						 scene::PlanetBiomeTable()[biome].Name,
						 seeds[planet],
						 layer
					 )) {
					uint32_t &left = rows[planet][comer.Place];
					left &= ~(uint32_t{1} << biome);
					if (left == 0) left = NO_BIOME;
					// Two planets may come upon one name.
					const std::string name = comer.Recipe.Name;
					for (const char *const further :
						 {" II", " III", " IV", " V", " VI", " VII", " VIII", " IX"})
						if (known.contains(comer.Recipe.Name)) comer.Recipe.Name = name + further;
					known.try_emplace(comer.Recipe.Name, species.Recipes.size());
					species.Recipes.push_back(Held(store, std::move(comer.Recipe)));
					rows[planet].resize(species.Recipes.size(), NO_BIOME);
					rows[planet].back() = uint32_t{1} << biome;
				}
			}
		}
		if (species.Recipes.size() == natives) return species;
		species.Biomes.clear();
		for (std::vector<uint32_t> &row : rows) {
			row.resize(species.Recipes.size(), NO_BIOME);
			species.Biomes.insert(species.Biomes.end(), row.begin(), row.end());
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
