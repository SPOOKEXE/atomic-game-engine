#include "FarWoodsTable.hpp"

#include "Seeds.hpp"

#include <engine/scene/planets/PlanetBiomes.hpp>
#include <engine/vegetation/Biomes.hpp>
#include <engine/vegetation/PlanetWoods.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>

namespace engine::vegetation {
	namespace {
		using core::Color3;
		using scene::FarWoods;

		// The trees of a biome, by how common each is and by the ground its crown covers.
		struct Kinds {
			// Of all sums below.
			float Crowns = 0.0f;
			// The share of the crowns that are cones.
			float Pointed = 0.0f;
			float Spread = 0.0f, Height = 0.0f;
			Color3 Leaves{0.0f, 0.0f, 0.0f};
			// How far the leaves of its trees are from their mean colour, as a share of it.
			Color3 Differ{0.0f, 0.0f, 0.0f};
		};
		class Counted {
		  public:
			void Add(const SpeciesRecipe &recipe) {
				if (recipe.Layer != Stratum::Canopy) return;
				const float by = recipe.Abundance * recipe.Spread * recipe.Spread;
				Sum.Crowns += by;
				if (recipe.Crown == CrownShape::Cone) Sum.Pointed += by;
				Sum.Spread += recipe.Spread * by;
				Sum.Height += recipe.Height * by;
				Sum.Leaves = Sum.Leaves + recipe.LeafColour * by;
				Squares = Squares + recipe.LeafColour * recipe.LeafColour * by;
			}
			Kinds Mean() const {
				if (Sum.Crowns <= 0.0f) return {};
				const float by = 1.0f / Sum.Crowns;
				const auto differ = [&](float sum, float squared) {
					const float middle = sum * by;
					return std::sqrt(std::max(squared * by - middle * middle, 0.0f)) /
						   std::max(middle, 1e-4f);
				};
				return {
					Sum.Crowns,
					Sum.Pointed * by,
					Sum.Spread * by,
					Sum.Height * by,
					Sum.Leaves * by,
					{differ(Sum.Leaves.R, Squares.R),
					 differ(Sum.Leaves.G, Squares.G),
					 differ(Sum.Leaves.B, Squares.B)}
				};
			}

		  private:
			Kinds Sum;
			Color3 Squares{0.0f, 0.0f, 0.0f};
		};

		// The wood of each biome as this layer grows it. `BiomeWoods` was measured on the built-in species,
		// so what a layer's own or invented ones are beside those is what its wood is beside that.
		struct Grown {
			BiomeWood Wood;
			Kinds Of;
		};
		std::array<Grown, scene::PLANET_BIOMES>
		GrownBy(std::span<const SpeciesRecipe> species, std::span<const uint32_t> biomes) {
			std::array<Grown, scene::PLANET_BIOMES> all{};
			for (size_t biome = 0; biome < all.size(); ++biome) {
				Counted own, usual;
				for (size_t index = 0; index < std::min(species.size(), biomes.size()); ++index)
					if ((biomes[index] >> biome & 1) != 0) own.Add(species[index]);
				if (const Biome *const known = FindBiome(scene::PlanetBiomeTable()[biome].Name))
					for (const std::string_view name : known->Planet)
						if (const SpeciesRecipe *const recipe = FindBuiltInSpecies(name)) usual.Add(*recipe);
				Grown &grown = all[biome];
				grown = {BiomeWoods()[biome], own.Mean()};
				const Kinds from = usual.Mean();
				if (from.Crowns <= 0.0f || grown.Of.Crowns <= 0.0f) continue;
				const auto beside = [](float is, float was) {
					return std::clamp(is / std::max(was, 1e-4f), 0.25f, 4.0f);
				};
				grown.Wood.CrownWidth *= beside(grown.Of.Spread, from.Spread);
				grown.Wood.Height *= beside(grown.Of.Height, from.Height);
				grown.Wood.Colour = grown.Wood.Colour * Color3{
															beside(grown.Of.Leaves.R, from.Leaves.R),
															beside(grown.Of.Leaves.G, from.Leaves.G),
															beside(grown.Of.Leaves.B, from.Leaves.B)
														};
			}
			return all;
		}

		uint8_t Part(float share) {
			return uint8_t(std::clamp(share, 0.0f, 1.0f) * 255.0f + 0.5f);
		}
	}

	std::shared_ptr<const FarWoods> MakeFarWoods(
		std::span<const SpeciesRecipe> species,
		std::span<const uint32_t> biomes,
		uint64_t seed,
		float density,
		float from
	) {
		const std::array<Grown, scene::PLANET_BIOMES> grown = GrownBy(species, biomes);
		const float stands = std::clamp(density, 0.0f, 1.0f);
		auto pages = std::make_shared<std::vector<std::array<uint8_t, 4>>>(FarWoods::PAGE * 3);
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
					float whole = 0.0f, open = 0.0f, cones = 0.0f;
					Color3 spread{0.0f, 0.0f, 0.0f};
					WoodSample wood;
					for (size_t biome = 0; biome < shares.size(); ++biome) {
						const BiomeWood &own = grown[biome].Wood;
						const float cover = shares[biome] * own.Cover * stands;
						if (own.Stands == WoodStand::None || cover <= 0.0f) continue;
						whole += cover;
						if (own.Stands == WoodStand::Thin) open += cover;
						wood.CrownWidth += own.CrownWidth * cover;
						wood.Height += own.Height * cover;
						wood.Colour = wood.Colour + own.Colour * cover;
						cones += grown[biome].Of.Pointed * cover;
						spread = spread + grown[biome].Of.Differ * cover;
					}
					if (whole <= 0.0f) continue;
					const float by = 1.0f / whole;
					(*pages)[at] = {
						Part(whole),
						Part(open),
						Part(PlanetWoods::PartOf(shares)),
						Part(wood.Height * by / FarWoods::TALLEST)
					};
					(*pages)[at + FarWoods::PAGE] = {
						Part(std::sqrt(wood.Colour.R * by)),
						Part(std::sqrt(wood.Colour.G * by)),
						Part(std::sqrt(wood.Colour.B * by)),
						Part(wood.CrownWidth * by / FarWoods::WIDEST)
					};
					(*pages)[at + FarWoods::PAGE * 2] = {
						Part(cones * by), Part(spread.R * by), Part(spread.G * by), Part(spread.B * by)
					};
				}
		auto woods = std::make_shared<FarWoods>();
		woods->From = from;
		woods->Stands = stands;
		woods->Shift = scene::WoodShiftOf(seed);
		uint64_t signature =
			Combine(Combine(seed, std::bit_cast<uint32_t>(from)), std::bit_cast<uint32_t>(stands));
		for (const std::array<uint8_t, 4> &texel : *pages)
			signature = Combine(signature, std::bit_cast<uint32_t>(texel));
		woods->Signature = signature == 0 ? 1 : signature;
		woods->Pages = std::move(pages);
		return woods;
	}
}
