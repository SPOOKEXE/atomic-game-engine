#include "Seeds.hpp"

#include <engine/vegetation/Biomes.hpp>
#include <engine/vegetation/Invented.hpp>

#include <algorithm>
#include <array>
#include <string>

namespace engine::vegetation {

	namespace {
		// Beginnings and ends of names. A name has one of each, picked so that no two species of a
		// world share both.
		constexpr std::array<std::string_view, 32> HEADS{"Al",	"Bre", "Cor",  "Dru", "El",	 "Fen",	 "Gal",
														 "Hes", "Ir",  "Jun",  "Kel", "Lum", "Mar",	 "Nor",
														 "Os",	"Pel", "Quil", "Ras", "Sel", "Tar",	 "Ul",
														 "Var", "Wen", "Xan",  "Yar", "Zel", "Thal", "Bor",
														 "Cal", "Mir", "Syl",  "Vel"};
		constexpr std::array<std::string_view, 32> TAILS{
			"adra", "ane",	"aris", "aska", "ath", "elia", "ella", "ena", "eris", "esh", "etta",
			"ian",	"ida",	"illa", "imor", "ine", "ira",  "ith",  "oka", "olen", "ona", "ora",
			"orin", "osta", "oth",	"ova",	"uin", "ula",  "una",  "ura", "usk",  "yra"
		};
		constexpr uint32_t NAMED_NUMBERS = 32;
	}

	uint32_t InventedSpeciesCount(std::string_view biome) {
		const Biome *known = FindBiome(biome);
		return known == nullptr || known->Planet.empty() ? 0 : 6;
	}

	std::optional<SpeciesRecipe>
	InventSpecies(uint64_t seed, std::string_view biome, uint32_t number, float strangeness) {
		(void)strangeness;
		const Biome *known = FindBiome(biome);
		if (known == nullptr || known->Planet.empty()) return std::nullopt;
		const std::string_view parent = known->Planet[number % known->Planet.size()];
		SpeciesRecipe recipe = *FindBuiltInSpecies(parent);
		const auto place = static_cast<uint64_t>(known - BuiltInBiomes().data());
		const uint64_t shuffled =
			((place * NAMED_NUMBERS + number) * (2 * (seed & 0xffff) + 1) + (seed >> 16)) % 1024;
		recipe.Name = std::string(HEADS[shuffled / 32]) + std::string(TAILS[shuffled % 32]);
		Stream random(Combine(Combine(seed, HashText(biome)), number));
		recipe.Height *= random.Range(0.8f, 1.25f);
		ClampSpecies(recipe);
		return recipe;
	}
}
