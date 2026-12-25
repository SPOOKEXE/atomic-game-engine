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

		constexpr std::array BIOMES{
			Biome{"Boreal Forest", "Spruce, pine and birch over heather, fern and moss.", BOREAL},
			Biome{"Desert", "Cactus and agave with sparse dry grass.", DESERT},
			Biome{"Meadow", "Grasses, flowers and moss with no trees.", MEADOW},
			Biome{"Savanna", "Scattered acacia over tall dry grass.", SAVANNA},
			Biome{"Temperate Forest", "Broadleaf wood that opens into meadow where it is dry.", TEMPERATE},
			Biome{"Tropical Shore", "Palms, ferns and lush grass.", TROPICAL},
			Biome{"Wetland", "Willow and birch among reeds and sedge.", WETLAND},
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
