#include "FarWoodsTable.hpp"

#include "ClimateRules.hpp"
#include "LowPlants.hpp"
#include "RoundPlacement.hpp"
#include "Seeds.hpp"

#include <engine/scene/planets/PlanetBiomes.hpp>
#include <engine/vegetation/Biomes.hpp>
#include <engine/vegetation/Colour.hpp>
#include <engine/vegetation/Layer.hpp>
#include <engine/vegetation/PlanetWoods.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>

namespace engine::vegetation {
	namespace {
		using core::Color3;
		using scene::FarWoods;

		// Trees of some kinds, by how common each is and by the ground its crown covers.
		struct Kinds {
			float Crowns = 0.0f;
			float Spread = 0.0f, Height = 0.0f;

			void Add(const SpeciesRecipe &recipe) {
				// Giants keep each other so far off that only so many of those that would come stand.
				constexpr float GIANTS = 0.15f;
				const float by = recipe.Abundance * recipe.Spread * recipe.Spread *
								 (recipe.Spacing >= GIANT_SPACING ? GIANTS : 1.0f);
				Crowns += by;
				Spread += recipe.Spread * by;
				Height += recipe.Height * by;
			}
			// The same for one crown.
			Kinds Mean() const {
				const float by = Crowns > 0.0f ? 1.0f / Crowns : 0.0f;
				return {Crowns, Spread * by, Height * by};
			}
		};
		// The wood of each biome as this layer grows it. `BiomeWoods` was measured on the built-in species,
		// so what a layer's own or invented ones are beside those is what its wood is beside that.
		std::array<BiomeWood, scene::PLANET_BIOMES>
		GrownBy(std::span<const SpeciesRecipe> species, std::span<const uint32_t> biomes) {
			std::array<BiomeWood, scene::PLANET_BIOMES> all{};
			for (size_t biome = 0; biome < all.size(); ++biome) {
				BiomeWood &wood = all[biome];
				wood = BiomeWoods()[biome];
				Kinds usual, own;
				if (const Biome *const known = FindBiome(scene::PlanetBiomeTable()[biome].Name))
					for (const std::string_view name : known->Planet)
						if (const SpeciesRecipe *const recipe = FindBuiltInSpecies(name);
							recipe != nullptr && recipe->Layer == Stratum::Canopy)
							usual.Add(*recipe);
				for (size_t index = 0; index < std::min(species.size(), biomes.size()); ++index)
					if (species[index].Layer == Stratum::Canopy && (biomes[index] >> biome & 1) != 0)
						own.Add(species[index]);
				if (usual.Crowns <= 0.0f || own.Crowns <= 0.0f) continue;
				const Kinds was = usual.Mean(), is = own.Mean();
				const auto beside = [](float now, float then) {
					return std::clamp(now / std::max(then, 1e-4f), 0.25f, 4.0f);
				};
				wood.CrownWidth *= beside(is.Spread, was.Spread);
				wood.Height *= beside(is.Height, was.Height);
			}
			return all;
		}

		// The trees of a climate in the row that `scene::GroveShare` tells of, as `Placement.cpp` picks them.
		class TreeRow {
		  public:
			// The mean linear colour of the trees in one stretch of the row, and how many of them are cones.
			struct Stretch {
				Color3 Leaves{0.0f, 0.0f, 0.0f};
				float Pointed = 0.0f;
			};
			struct Stretches {
				std::array<Stretch, FarWoods::KINDS> Kinds{};
				// Of all those that stand on steep land.
				Stretch Steep;
			};

			TreeRow(
				std::span<const SpeciesRecipe> species,
				std::span<const uint32_t> biomes,
				const PlacementSettings &settings
			)
				: Settings(settings) {
				for (size_t index = 0; index < std::min(species.size(), biomes.size()); ++index)
					if (species[index].Layer == Stratum::Canopy && species[index].Abundance > 0.0f &&
						biomes[index] != 0)
						Trees.push_back({&species[index], biomes[index], GrovePlaceOf(species[index])});
				std::ranges::sort(Trees, {}, &Tree::Place);
			}

			// @param woody As `PlanetWoods::WoodySharesOf` has it.
			// @param water Metres over the water.
			Stretches
			At(const scene::PlanetBiomeShares &woody,
			   const scene::PlanetClimate &climate,
			   float water) const {
				// What patches of `Placement.cpp` leave of a kind on average.
				constexpr float PATCHES = 0.8f;
				ClimateSample sample;
				sample.Temperature = climate.Temperature;
				sample.Moisture = climate.Moisture;
				sample.Fertility =
					std::clamp(Settings.Climate.Fertility - (climate.Rock - 0.5f) * 0.3f, 0.0f, 1.0f);
				sample.WaterDistance = water;
				const Color3 ground = GroundColour(Settings.Palette, sample, 1.0f, 0.0f);
				struct Grown {
					float Weight, OnSteep;
					Stretch Looks;
				};
				std::vector<Grown> row;
				float whole = 0.0f;
				// Giants are few and in no grove, so they count only where nothing else grows.
				bool giants = true;
				for (const Tree &tree : Trees) {
					float share = 0.0f;
					for (size_t biome = 0; biome < woody.size(); ++biome)
						if ((tree.Biomes >> biome & 1) != 0) share += woody[biome];
					if (share <= 0.0f) continue;
					const SpeciesRecipe &recipe = *tree.Recipe;
					const float health =
						Suitability(recipe.WaterDistance, water) *
						Suitability(recipe.Fertility, sample.Fertility) *
						(0.25f + 0.75f * Suitability(recipe.Temperature, climate.Temperature) *
									 Suitability(recipe.Moisture, climate.Moisture));
					const float weight =
						share * health * recipe.Abundance * (1.0f - (1.0f - PATCHES) * recipe.PatchStrength);
					const bool giant = recipe.Spacing >= GIANT_SPACING;
					if (weight <= 0.0f || (giant && !giants)) continue;
					if (giants && !giant) {
						giants = false;
						row.clear();
						whole = 0.0f;
					}
					whole += weight;
					// As `TintOf` of `Placement.cpp` has it.
					const float turned =
						std::max((1.0f - health) * 0.1f, AutumnInSeason(recipe, Settings.Season) * 0.8f);
					row.push_back(
						{weight,
						 weight * Suitability(recipe.Slope, FarWoods::STEEP),
						 {MixPerceptual(LeavesOnGround(recipe, ground), recipe.AutumnColour, turned),
						  recipe.Crown == CrownShape::Cone ? 1.0f : 0.0f}}
					);
				}
				Stretches all;
				float steep = 0.0f;
				for (const Grown &tree : row)
					steep += tree.OnSteep;
				float upTo = 0.0f;
				for (const Grown &tree : row) {
					const float from = upTo;
					upTo += tree.Weight / whole * float(FarWoods::KINDS);
					const float by = steep > 0.0f ? tree.OnSteep / steep : tree.Weight / whole;
					all.Steep.Leaves = all.Steep.Leaves + tree.Looks.Leaves * by;
					all.Steep.Pointed += tree.Looks.Pointed * by;
					for (size_t kind = 0; kind < all.Kinds.size(); ++kind) {
						const float in =
							std::max(std::min(upTo, float(kind + 1)) - std::max(from, float(kind)), 0.0f);
						all.Kinds[kind].Leaves = all.Kinds[kind].Leaves + tree.Looks.Leaves * in;
						all.Kinds[kind].Pointed += tree.Looks.Pointed * in;
					}
				}
				return all;
			}

		  private:
			struct Tree {
				const SpeciesRecipe *Recipe;
				uint32_t Biomes;
				uint64_t Place;
			};
			const PlacementSettings &Settings;
			std::vector<Tree> Trees;
		};

		uint8_t Part(float share) {
			return uint8_t(std::clamp(share, 0.0f, 1.0f) * 255.0f + 0.5f);
		}
	}

	namespace {
		std::array<uint8_t, 4> Texel(const Color3 &colour, float share) {
			return {
				Part(std::sqrt(colour.R)), Part(std::sqrt(colour.G)), Part(std::sqrt(colour.B)), Part(share)
			};
		}
	}

	namespace {
		// @param pages Room for `FarWoods::PAGES`.
		void WriteTable(
			std::span<const SpeciesRecipe> species,
			std::span<const uint32_t> biomes,
			const PlacementSettings &settings,
			float stands,
			std::array<uint8_t, 4> *pages
		) {
			const std::array<BiomeWood, scene::PLANET_BIOMES> grown = GrownBy(species, biomes);
			const TreeRow trees(species, biomes, settings);
			// Where the pages of the low plants begin.
			constexpr size_t LOWS = FarWoods::PAGE * (2 + FarWoods::KINDS);
			const LowPlants low(species, biomes, settings);
			// Metres over the water: where reeds stand, and where none do any more. Rows of the table are
			// further apart than that, so the edge has a page of its own.
			constexpr float EDGE = 0.2f, DRY = SHORE;
			size_t at = 0;
			for (uint32_t water = 0; water < FarWoods::WATERS; ++water)
				for (uint32_t damp = 0; damp < FarWoods::DAMPS; ++damp)
					for (uint32_t warmth = 0; warmth < FarWoods::WARMTHS; ++warmth, ++at) {
						const scene::PlanetClimate climate{
							FarWoods::COLDEST + (FarWoods::WARMEST - FarWoods::COLDEST) * float(warmth) /
													float(FarWoods::WARMTHS - 1),
							float(damp) / float(FarWoods::DAMPS - 1),
							0.5f
						};
						const float over = FarWoods::HIGHEST * float(water) / float(FarWoods::WATERS - 1);
						const scene::PlanetBiomeShares shares = scene::PlanetBiomesOf(climate, over);
						const float dry = std::max(over, DRY);
						const LowStand shrubs = low.At(Stratum::Understory, shares, climate, dry),
									   grass = low.At(Stratum::Ground, shares, climate, dry),
									   edge = low.At(
										   Stratum::Ground,
										   scene::PlanetBiomesOf(climate, EDGE),
										   climate,
										   EDGE
									   );
						pages[at + LOWS] = {
							Part(shrubs.Cover),
							Part(shrubs.Height / FarWoods::SHRUB_TALLEST),
							Part(shrubs.Width / FarWoods::SHRUB_WIDEST),
							Part(shrubs.Hides / std::max(shrubs.Cover, 1e-4f))
						};
						pages[at + LOWS + FarWoods::PAGE * 1] = Texel(shrubs.Colour, grass.Hides);
						pages[at + LOWS + FarWoods::PAGE * 2] = Texel(shrubs.Darker, shrubs.Dark);
						pages[at + LOWS + FarWoods::PAGE * 3] =
							Texel(grass.Colour, grass.Height / FarWoods::GRASS_TALLEST);
						pages[at + LOWS + FarWoods::PAGE * 4] = {
							Part(shares[size_t(scene::PlanetBiome::Desert)]),
							Part(shares[size_t(scene::PlanetBiome::TropicalShore)]),
							Part(shrubs.Bushes),
							0
						};
						pages[at + LOWS + FarWoods::PAGE * 6] = Texel(edge.Colour, edge.Hides);
						const scene::PlanetBiomeShares woody = PlanetWoods::WoodySharesOf(shares);
						float whole = 0.0f, open = 0.0f;
						WoodSample wood;
						for (size_t biome = 0; biome < shares.size(); ++biome) {
							const BiomeWood &own = grown[biome];
							const float cover = woody[biome] * own.Cover * stands;
							if (own.Stands == WoodStand::None || cover <= 0.0f) continue;
							whole += cover;
							if (own.Stands == WoodStand::Thin) open += cover;
							wood.CrownWidth += own.CrownWidth * cover;
							wood.Height += own.Height * cover;
						}
						if (whole <= 0.0f) continue;
						const float by = 1.0f / whole;
						const TreeRow::Stretches grows = trees.At(woody, climate, over);
						const auto &row = grows.Kinds;
						// No tree of these biomes bears it there.
						if (row[0].Leaves.G <= 0.0f) continue;
						TreeRow::Stretch all;
						for (size_t kind = 0; kind < row.size(); ++kind) {
							constexpr float EACH = 1.0f / float(FarWoods::KINDS);
							all.Leaves = all.Leaves + row[kind].Leaves * EACH;
							all.Pointed += row[kind].Pointed * EACH;
							pages[at + FarWoods::PAGE * (2 + kind)] =
								Texel(row[kind].Leaves, row[kind].Pointed);
						}
						pages[at] = {
							Part(whole),
							Part(open),
							Part(PlanetWoods::PartOf(shares)),
							Part(wood.Height * by / FarWoods::TALLEST)
						};
						pages[at + FarWoods::PAGE] =
							Texel(all.Leaves, wood.CrownWidth * by / FarWoods::WIDEST);
						pages[at + LOWS + FarWoods::PAGE * 4][3] = Part(all.Pointed);
						pages[at + LOWS + FarWoods::PAGE * 5] =
							Texel(grows.Steep.Leaves, grows.Steep.Pointed);
					}
		}

		thread_local uint64_t MADE = 0;
	}

	uint64_t FarWoodsMadeHere() {
		return MADE;
	}

	std::shared_ptr<const FarWoods> MakeFarWoods(
		std::span<const SpeciesRecipe> species,
		std::span<const uint32_t> biomes,
		const PlacementSettings &settings,
		const PlantReach &reach,
		const std::atomic<bool> &cancelled
	) {
		const float stands = std::clamp(settings.Density, 0.0f, 1.0f);
		const size_t planets = species.empty() ? 1 : std::max(biomes.size() / species.size(), size_t{1});
		constexpr size_t TABLE = FarWoods::PAGE * FarWoods::PAGES;
		auto pages = std::make_shared<std::vector<std::array<uint8_t, 4>>>(TABLE * planets);
		for (size_t planet = 0; planet < planets; ++planet) {
			if (cancelled.load(std::memory_order_relaxed)) return nullptr;
			const std::span<const uint32_t> rows = BiomesOn(biomes, species.size(), planet);
			std::vector<uint32_t> known(rows.begin(), rows.end());
			for (uint32_t &one : known)
				one &= (1u << scene::PLANET_BIOMES) - 1;
			WriteTable(species, known, settings, stands, pages->data() + TABLE * planet);
			++MADE;
		}
		auto woods = std::make_shared<FarWoods>();
		woods->From = reach.Trees;
		woods->GrassTo = reach.Grass;
		woods->ShrubsTo = reach.Shrubs;
		woods->Stands = stands;
		woods->Shade = reach.Shade;
		woods->Shift = scene::WoodShiftOf(settings.Seed);
		woods->Planets = uint32_t(planets);
		uint64_t signature = settings.Seed;
		for (const float number : {reach.Trees, reach.Grass, reach.Shrubs, reach.Shade, stands})
			signature = Combine(signature, std::bit_cast<uint32_t>(number));
		for (const std::array<uint8_t, 4> &texel : *pages)
			signature = Combine(signature, std::bit_cast<uint32_t>(texel));
		woods->Signature = signature == 0 ? 1 : signature;
		woods->Pages = std::move(pages);
		return woods;
	}
}
