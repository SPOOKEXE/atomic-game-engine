#include "FarWoodsTable.hpp"

#include "LowPlants.hpp"
#include "Seeds.hpp"

#include <engine/scene/planets/PlanetBiomes.hpp>
#include <engine/vegetation/Biomes.hpp>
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
			// The share of the crowns that are cones.
			float Pointed = 0.0f;
			float Spread = 0.0f, Height = 0.0f;
			Color3 Leaves{0.0f, 0.0f, 0.0f}, Squares{0.0f, 0.0f, 0.0f};

			void Add(const SpeciesRecipe &recipe) {
				const float by = recipe.Abundance * recipe.Spread * recipe.Spread;
				Crowns += by;
				if (recipe.Crown == CrownShape::Cone) Pointed += by;
				Spread += recipe.Spread * by;
				Height += recipe.Height * by;
				Leaves = Leaves + recipe.LeafColour * by;
				Squares = Squares + recipe.LeafColour * recipe.LeafColour * by;
			}
			// The same for one crown.
			Kinds Mean() const {
				const float by = Crowns > 0.0f ? 1.0f / Crowns : 0.0f;
				return {Crowns, Pointed * by, Spread * by, Height * by, Leaves * by, Squares * by};
			}
		};
		// How far a colour differs from tree to tree, as a share of it.
		float Differs(float mean, float square) {
			return std::sqrt(std::max(square - mean * mean, 0.0f)) / std::max(mean, 1e-4f);
		}
		float Luminance(const Color3 &colour) {
			return colour.R * 0.2126f + colour.G * 0.7152f + colour.B * 0.0722f;
		}

		// The wood of each biome as this layer grows it. `BiomeWoods` was measured on the built-in species,
		// so what a layer's own or invented ones are beside those is what its wood is beside that.
		struct Grown {
			BiomeWood Wood;
			// The share of the crowns whose trees are darker than the mean, and their linear colour.
			float Dark = 0.0f;
			Color3 Darker{0.0f, 0.0f, 0.0f};
			// How much of the darker and of the lighter crowns are cones.
			std::array<float, 2> Pointed{};
			// Of red and green, among trees as dark as each other.
			std::array<float, 2> Differ{};
		};
		std::array<Grown, scene::PLANET_BIOMES>
		GrownBy(std::span<const SpeciesRecipe> species, std::span<const uint32_t> biomes) {
			std::array<Grown, scene::PLANET_BIOMES> all{};
			for (size_t biome = 0; biome < all.size(); ++biome) {
				Grown &grown = all[biome];
				grown.Wood = BiomeWoods()[biome];
				Kinds usual, own;
				if (const Biome *const known = FindBiome(scene::PlanetBiomeTable()[biome].Name))
					for (const std::string_view name : known->Planet)
						if (const SpeciesRecipe *const recipe = FindBuiltInSpecies(name);
							recipe != nullptr && recipe->Layer == Stratum::Canopy)
							usual.Add(*recipe);
				const auto each = [&](const auto &visit) {
					for (size_t index = 0; index < std::min(species.size(), biomes.size()); ++index)
						if (species[index].Layer == Stratum::Canopy && (biomes[index] >> biome & 1) != 0)
							visit(species[index]);
				};
				each([&](const SpeciesRecipe &recipe) { own.Add(recipe); });
				if (usual.Crowns <= 0.0f || own.Crowns <= 0.0f) continue;
				const Kinds was = usual.Mean(), is = own.Mean();
				std::array<Kinds, 2> halves;
				each([&](const SpeciesRecipe &recipe) {
					halves[Luminance(recipe.LeafColour) < Luminance(is.Leaves) ? 0 : 1].Add(recipe);
				});
				const auto beside = [](float now, float then) {
					return std::clamp(now / std::max(then, 1e-4f), 0.25f, 4.0f);
				};
				const auto lit = [&](const Color3 &leaves) {
					const Color3 &told = BiomeWoods()[biome].Colour;
					return Color3{
						told.R * beside(leaves.R, was.Leaves.R),
						told.G * beside(leaves.G, was.Leaves.G),
						told.B * beside(leaves.B, was.Leaves.B)
					};
				};
				grown.Wood.CrownWidth *= beside(is.Spread, was.Spread);
				grown.Wood.Height *= beside(is.Height, was.Height);
				grown.Wood.Colour = lit(is.Leaves);
				grown.Dark = halves[0].Crowns / own.Crowns;
				for (size_t half = 0; half < halves.size(); ++half) {
					const Kinds mean = halves[half].Mean();
					const float share = mean.Crowns / own.Crowns;
					grown.Pointed[half] = mean.Pointed;
					grown.Differ[0] += Differs(mean.Leaves.R, mean.Squares.R) * share;
					grown.Differ[1] += Differs(mean.Leaves.G, mean.Squares.G) * share;
					if (half == 0) grown.Darker = lit(mean.Leaves);
				}
			}
			return all;
		}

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
			const std::array<Grown, scene::PLANET_BIOMES> grown = GrownBy(species, biomes);
			const LowPlants low(species, biomes, settings);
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
						const scene::PlanetBiomeShares shares = scene::PlanetBiomesOf(
							climate, FarWoods::HIGHEST * float(water) / float(FarWoods::WATERS - 1)
						);
						const LowStand shrubs = low.At(Stratum::Understory, shares, climate),
									   grass = low.At(Stratum::Ground, shares, climate);
						pages[at + FarWoods::PAGE * 4] = {
							Part(shrubs.Cover),
							Part(shrubs.Height / FarWoods::SHRUB_TALLEST),
							Part(shrubs.Width / FarWoods::SHRUB_WIDEST),
							Part(shrubs.Hides / std::max(shrubs.Cover, 1e-4f))
						};
						pages[at + FarWoods::PAGE * 5] = Texel(shrubs.Colour, grass.Hides);
						pages[at + FarWoods::PAGE * 6] = Texel(shrubs.Darker, shrubs.Dark);
						pages[at + FarWoods::PAGE * 7] =
							Texel(grass.Colour, grass.Height / FarWoods::GRASS_TALLEST);
						pages[at + FarWoods::PAGE * 8] = {
							Part(shares[size_t(scene::PlanetBiome::Desert)]),
							Part(2.0f * shares[size_t(scene::PlanetBiome::TropicalShore)]),
							Part(shrubs.Bushes),
							0
						};
						const scene::PlanetBiomeShares woody = PlanetWoods::WoodySharesOf(shares);
						float whole = 0.0f, open = 0.0f;
						WoodSample wood;
						// Of the darker and of the lighter trees.
						std::array<float, 2> halves{}, cones{}, differ{};
						Color3 darker{0.0f, 0.0f, 0.0f};
						for (size_t biome = 0; biome < shares.size(); ++biome) {
							const Grown &of = grown[biome];
							const BiomeWood &own = of.Wood;
							const float cover = woody[biome] * own.Cover * stands;
							if (own.Stands == WoodStand::None || cover <= 0.0f) continue;
							whole += cover;
							if (own.Stands == WoodStand::Thin) open += cover;
							wood.CrownWidth += own.CrownWidth * cover;
							wood.Height += own.Height * cover;
							wood.Colour = wood.Colour + own.Colour * cover;
							const std::array<float, 2> parts{cover * of.Dark, cover * (1.0f - of.Dark)};
							darker = darker + of.Darker * parts[0];
							for (size_t half = 0; half < halves.size(); ++half) {
								halves[half] += parts[half];
								cones[half] += of.Pointed[half] * parts[half];
								differ[half] += of.Differ[half] * cover;
							}
						}
						if (whole <= 0.0f) continue;
						const float by = 1.0f / whole;
						const std::array<float, 2> each{
							1.0f / std::max(halves[0], 1e-6f), 1.0f / std::max(halves[1], 1e-6f)
						};
						pages[at] = {
							Part(whole),
							Part(open),
							Part(PlanetWoods::PartOf(shares)),
							Part(wood.Height * by / FarWoods::TALLEST)
						};
						pages[at + FarWoods::PAGE] = {
							Part(std::sqrt(wood.Colour.R * by)),
							Part(std::sqrt(wood.Colour.G * by)),
							Part(std::sqrt(wood.Colour.B * by)),
							Part(wood.CrownWidth * by / FarWoods::WIDEST)
						};
						pages[at + FarWoods::PAGE * 2] = {
							Part(cones[0] * each[0]),
							Part(cones[1] * each[1]),
							Part(differ[0] * by),
							Part(differ[1] * by)
						};
						pages[at + FarWoods::PAGE * 3] = {
							Part(std::sqrt(darker.R * each[0])),
							Part(std::sqrt(darker.G * each[0])),
							Part(std::sqrt(darker.B * each[0])),
							Part(halves[0] * by)
						};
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
		woods->Shift = scene::WoodShiftOf(settings.Seed);
		woods->Planets = uint32_t(planets);
		uint64_t signature = settings.Seed;
		for (const float number : {reach.Trees, reach.Grass, reach.Shrubs, stands})
			signature = Combine(signature, std::bit_cast<uint32_t>(number));
		for (const std::array<uint8_t, 4> &texel : *pages)
			signature = Combine(signature, std::bit_cast<uint32_t>(texel));
		woods->Signature = signature == 0 ? 1 : signature;
		woods->Pages = std::move(pages);
		return woods;
	}
}
