#include <engine/vegetation/Biomes.hpp>

#include <algorithm>
#include <array>

namespace engine::vegetation {

	namespace {
		constexpr std::array<std::string_view, 13> BOREAL{
			"Spruce",
			"Pine",
			"Birch",
			"Dead Tree",
			"Gorse",
			"Fallen Log",
			"Heather",
			"Fern",
			"Moss",
			"Fly Agaric",
			"Short Grass",
			"Sedge",
			"Feather Grass"
		};
		constexpr std::array<std::string_view, 7> DESERT{
			"Saguaro", "Barrel Cactus", "Agave", "Dead Tree", "Feather Grass", "Short Grass", "Sedge"
		};
		constexpr std::array<std::string_view, 12> MEADOW{
			"Meadow Grass",
			"Short Grass",
			"Coltsfoot",
			"Feather Grass",
			"Sedge",
			"Daisy",
			"Poppy",
			"Cornflower",
			"Buttercup",
			"Lupin",
			"Heather",
			"Moss"
		};
		constexpr std::array<std::string_view, 7> SAVANNA{
			"Acacia", "Dead Tree", "Gorse", "Agave", "Feather Grass", "Meadow Grass", "Sedge"
		};
		constexpr std::array<std::string_view, 21> TEMPERATE{
			"Oak",	   "Beech", "Birch",	  "Pine",		  "Willow",		 "Dead Tree",	  "Hazel",
			"Gorse",   "Fern",	"Fallen Log", "Meadow Grass", "Short Grass", "Feather Grass", "Sedge",
			"Bulrush", "Daisy", "Buttercup",  "Lupin",		  "Heather",	 "Moss",		  "Fly Agaric"
		};
		constexpr std::array<std::string_view, 7> TROPICAL{
			"Palm", "Fern", "Agave", "Meadow Grass", "Short Grass", "Bulrush", "Moss"
		};
		constexpr std::array<std::string_view, 8> WETLAND{
			"Willow", "Birch", "Bulrush", "Sedge", "Meadow Grass", "Buttercup", "Fern", "Moss"
		};

		// Stand-ins of the climate next to theirs, until their own species are drawn.
		constexpr std::array BIOMES{
			Biome{"Boreal Forest", "Spruce, pine and birch over heather, fern and moss.", BOREAL, BOREAL},
			Biome{"Cold Steppe", "Short pale grass with a lone low tree.", MEADOW, MEADOW},
			Biome{"Desert", "Cactus and agave with sparse dry grass.", DESERT, DESERT},
			Biome{"Dry Scrub", "Low crooked trees and bushes on pale earth.", SAVANNA, SAVANNA},
			Biome{"Dry Tropical Forest", "Light crowns and swollen trunks over red earth.", SAVANNA, SAVANNA},
			Biome{"Ice", "Bare ice, where nothing grows.", {}, {}},
			Biome{"Meadow", "Grasses, flowers and moss with no trees.", MEADOW, MEADOW},
			Biome{"Rain Forest", "Tall trunks on buttress roots under a closed roof.", TROPICAL, TROPICAL},
			Biome{"Savanna", "Scattered acacia over tall dry grass.", SAVANNA, SAVANNA},
			Biome{
				"Temperate Forest",
				"Broadleaf wood that opens into meadow where it is dry.",
				TEMPERATE,
				TEMPERATE
			},
			Biome{"Temperate Rain Forest", "Very tall trees with moss on them over fern.", BOREAL, BOREAL},
			Biome{"Tropical Shore", "Palms, ferns and lush grass.", TROPICAL, TROPICAL},
			Biome{"Tundra", "Heather and moss with trees no higher than a knee.", WETLAND, WETLAND},
			Biome{"Wetland", "Willow and birch among reeds and sedge.", WETLAND, WETLAND},
		};
	}

	std::span<const Biome> BuiltInBiomes() {
		return BIOMES;
	}

	const Biome *FindBiome(std::string_view name) {
		const auto found = std::ranges::find(BIOMES, name, &Biome::Name);
		return found == BIOMES.end() ? nullptr : &*found;
	}
}
