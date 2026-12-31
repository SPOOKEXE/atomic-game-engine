#include "LowPlants.hpp"

#include "ClimateRules.hpp"

#include <engine/scene/planets/FarWoods.hpp>
#include <engine/vegetation/Colour.hpp>
#include <engine/vegetation/Growth.hpp>
#include <engine/vegetation/Placement.hpp>
#include <engine/vegetation/PlanetWoods.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace engine::vegetation {
	namespace {
		// What `PatchOf` of `Placement.cpp` is on average over the noise it is given.
		constexpr float PATCHES = 0.8f;
		// And `SizeOf`, which leans ground cover to the low side.
		constexpr float LEANS = -0.15f;

		// `THICK` of `Placement.cpp`: what thickets and the land between have of a full stand, on average.
		constexpr float LONE = 0.1f, THICK = LONE + (1.0f - LONE) * scene::THICKETS;
		// The mean of the square of `scene::ThicketAt`, measured.
		constexpr float SQUARES = 0.4615f;
		// The share of the land that would have the same shrubs if they stood as close as this all over it:
		// they thin out to the rim of a thicket and of a bush.
		constexpr float IN_THICKETS = THICK * THICK /
									  (LONE * LONE + 2.0f * LONE * (1.0f - LONE) * scene::THICKETS +
									   (1.0f - LONE) * (1.0f - LONE) * SQUARES);
		constexpr float IN_BUSHES = IN_THICKETS * scene::THICKETS * scene::THICKETS / SQUARES;

		bool InBushes(const SpeciesRecipe &recipe) {
			return recipe.Spacing >= 1.0f;
		}

		// Square metres of the ground that the leaves and the petals of a grown plant hide from straight
		// above, if none lies over another.
		std::pair<float, float> LeavesOf(const SpeciesRecipe &recipe) {
			// Blades are points at their end, bend over and are not all as long.
			const float blades = recipe.BladeCount * recipe.BladeWidth * recipe.Height * 0.31f;
			const float outline = recipe.Spread * recipe.Spread * std::numbers::pi_v<float>;
			switch (recipe.Form) {
			case PlantForm::Grass:
				return {blades, 0.0f};
			case PlantForm::Flower:
				return {
					blades,
					recipe.FlowerCount * recipe.PetalCount * recipe.PetalLength * recipe.PetalLength *
						recipe.PetalWidth * 0.6f
				};
			case PlantForm::Tree:
			case PlantForm::Shrub:
				return {
					recipe.LeafCount * recipe.LeafLength * recipe.LeafLength * recipe.LeafWidth * 0.35f, 0.0f
				};
			case PlantForm::Litter:
				return {recipe.BladeCount * recipe.BladeWidth * recipe.BladeWidth * 0.4f, 0.0f};
			default:
				return {outline, 0.0f};
			}
		}
		float Luminance(const core::Color3 &colour) {
			return colour.R * 0.2126f + colour.G * 0.7152f + colour.B * 0.0722f;
		}
	}

	LowPlants::LowPlants(
		std::span<const SpeciesRecipe> species,
		std::span<const uint32_t> biomes,
		const PlacementSettings &settings
	)
		: Settings(settings) {
		const auto demands = DemandOf(species, settings.Density, true);
		for (size_t stratum = 0; stratum < STRATUM_COUNT; ++stratum)
			Apart[stratum] = std::max(static_cast<float>(demands[stratum].Spacing), 0.05f);
		for (size_t index = 0; index < std::min(species.size(), biomes.size()); ++index) {
			const SpeciesRecipe &recipe = species[index];
			if (recipe.Layer == Stratum::Canopy || recipe.Abundance <= 0.0f || biomes[index] == 0) continue;
			Kind kind{&recipe, biomes[index]};
			float cubes = 0.0f;
			for (uint32_t variant = 0; variant < PLANT_VARIANTS; ++variant) {
				const float radius = CrownRadius(recipe, variant, 1.0f), square = radius * radius;
				kind.Square += square;
				cubes += square * radius;
				kind.Height += square * recipe.Height;
			}
			kind.Radius = cubes / std::max(kind.Square, 1e-6f);
			kind.Height /= std::max(kind.Square, 1e-6f);
			kind.Square /= static_cast<float>(PLANT_VARIANTS);
			const float lean = recipe.Layer == Stratum::Ground ? LEANS : 0.0f;
			const float scale = 1.0f + lean * recipe.SizeVariation;
			// A few large ones cover more than their number tells.
			kind.Square *= scale * scale + recipe.SizeVariation * recipe.SizeVariation / 3.0f;
			kind.Radius *= scale;
			kind.Height *= scale;
			const auto [leaves, petals] = LeavesOf(recipe);
			kind.Leaves = (leaves + petals) * scale * scale;
			kind.Petals = petals / std::max(leaves + petals, 1e-6f);
			Kinds[static_cast<size_t>(recipe.Layer)].push_back(kind);
		}
	}

	LowStand LowPlants::At(
		Stratum stratum,
		const scene::PlanetBiomeShares &shares,
		const scene::PlanetClimate &climate,
		float water
	) const {
		ClimateSample sample;
		sample.Temperature = climate.Temperature;
		sample.Moisture = MoistureBy(water, climate.Moisture);
		sample.Fertility = std::clamp(Settings.Climate.Fertility - (climate.Rock - 0.5f) * 0.3f, 0.0f, 1.0f);
		sample.WaterDistance = water;
		const core::Color3 ground = GroundColour(Settings.Palette, sample, 1.0f, 0.0f);
		const auto layer = static_cast<size_t>(stratum);
		const scene::PlanetBiomeShares mine =
			stratum == Stratum::Ground ? shares : PlanetWoods::WoodySharesOf(shares);
		struct Grown {
			const Kind *Of;
			float Weight, Health;
			core::Color3 Leaves;
		};
		std::vector<Grown> grown;
		grown.reserve(Kinds[layer].size());
		float whole = 0.0f;
		for (const Kind &kind : Kinds[layer]) {
			float share = 0.0f;
			for (size_t biome = 0; biome < mine.size(); ++biome)
				if ((kind.Biomes >> biome & 1) != 0) share += mine[biome];
			if (share <= 0.0f) continue;
			const SpeciesRecipe &recipe = *kind.Recipe;
			const float health = Suitability(recipe.Light, 1.0f) * Suitability(recipe.WaterDistance, water) *
								 Suitability(recipe.Fertility, sample.Fertility) *
								 (0.25f + 0.75f * Suitability(recipe.Temperature, climate.Temperature) *
											  Suitability(recipe.Moisture, sample.Moisture));
			const float weight =
				share * health * recipe.Abundance * (1.0f - (1.0f - PATCHES) * recipe.PatchStrength);
			if (weight <= 0.0f) continue;
			whole += weight;
			// As `TintOf` of `Placement.cpp` has it.
			const float turned =
				std::max((1.0f - health) * 0.1f, AutumnInSeason(recipe, Settings.Season) * 0.8f);
			const core::Color3 blended = LeavesOnGround(recipe, ground);
			const core::Color3 leaves = MixPerceptual(blended, recipe.AutumnColour, turned);
			grown.push_back({&kind, weight, health, leaves.Lerp(recipe.PetalColour, kind.Petals)});
		}
		LowStand stand;
		if (whole <= 0.0f) return stand;
		// Below one, part of the ground stays bare.
		const float taken = std::min(whole, 1.0f);
		const float stands = std::clamp(Settings.Density, 0.0f, 1.0f);
		// Shrubs leave gaps and stand closer beside them, but no closer than sites do. `SpacingFor` there.
		const auto grouped = [&](const Grown &plant) {
			if (stratum == Stratum::Ground) return 1.0f;
			return InBushes(*plant.Of->Recipe) ? THICK * scene::THICKETS : THICK;
		};
		const auto area = [](const Grown &plant) {
			const float scale = 0.75f + 0.25f * plant.Health;
			return plant.Of->Square * scale * scale * std::numbers::pi_v<float>;
		};
		float outlines = 0.0f, leaves = 0.0f, share = 0.0f;
		std::vector<float> covers(grown.size());
		for (size_t index = 0; index < grown.size(); ++index) {
			const Grown &plant = grown[index];
			// As many as are left when each site within the spacing of another has given way to it.
			const float own = std::max(plant.Of->Recipe->Spacing, 0.01f);
			const float apart = std::max(own * std::sqrt(grouped(plant)), std::min(Apart[layer], own));
			const float round = std::numbers::pi_v<float> * apart * apart;
			const float number = stands * grouped(plant) *
								 (1.0f - std::exp(-round * taken / (Apart[layer] * Apart[layer]))) / round *
								 plant.Weight / whole;
			covers[index] = number * area(plant);
			outlines += covers[index];
			share += (stratum == Stratum::Ground	? 1.0f
					  : InBushes(*plant.Of->Recipe) ? IN_BUSHES
													: IN_THICKETS) *
					 covers[index];
			if (InBushes(*plant.Of->Recipe)) stand.Bushes += covers[index];
			stand.Number += number;
			const float scale = 0.75f + 0.25f * plant.Health;
			leaves += number * plant.Of->Leaves * scale * scale;
			stand.Width += 2.0f * plant.Of->Radius * scale * covers[index];
			stand.Height += plant.Of->Height * scale * covers[index];
			stand.Colour = stand.Colour + plant.Leaves * covers[index];
		}
		const float by = 1.0f / std::max(outlines, 1e-9f);
		stand.Bushes *= by;
		stand.Width *= by;
		stand.Height *= by;
		stand.Colour = stand.Colour * by;
		// They stand on a share of the land alone and lie over each other there.
		share *= by;
		stand.Cover = share > 0.0f ? share * (1.0f - std::exp(-outlines / share)) : 0.0f;
		// Shrubs seldom lie over each other, and their leaves do.
		stand.Hides = stratum == Stratum::Ground ? 1.0f - std::exp(-leaves)
												 : stand.Cover * (1.0f - std::exp(-leaves * by));
		const float middle = Luminance(stand.Colour);
		float dark = 0.0f;
		for (size_t index = 0; index < grown.size(); ++index) {
			const core::Color3 &leaves = grown[index].Leaves;
			if (Luminance(leaves) >= middle) continue;
			dark += covers[index];
			stand.Darker = stand.Darker + leaves * covers[index];
		}
		stand.Dark = dark * by;
		stand.Darker = dark > 0.0f ? stand.Darker * (1.0f / dark) : stand.Colour;
		return stand;
	}
}
