#include <engine/vegetation/Biomes.hpp>

#include <algorithm>
#include <array>

namespace engine::vegetation {

	namespace {
		// The same list with Broom for Gorse, which is all yellow from afar.
		template <size_t COUNT>
		constexpr std::array<std::string_view, COUNT> WithBroom(std::array<std::string_view, COUNT> species) {
			std::ranges::replace(species, std::string_view("Gorse"), std::string_view("Broom"));
			return species;
		}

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

		// What stands in the biomes that came with planets, and in the older ones there. At most seven kinds
		// with a stem each, since a view has room for the far pictures of ten.
		constexpr std::array<std::string_view, BOREAL.size()> BOREAL_PLANET = WithBroom(BOREAL);
		constexpr std::array<std::string_view, TEMPERATE.size()> TEMPERATE_PLANET = WithBroom(TEMPERATE);
		constexpr std::array<std::string_view, 8> COLD_STEPPE{
			"Steppe Elm",
			"Sagebrush",
			"Steppe Fescue",
			"Feather Grass",
			"Short Grass",
			"Sedge",
			"Cornflower",
			"Tussock Grass"
		};
		constexpr std::array<std::string_view, 11> DRY_SCRUB{
			"Olive",
			"Juniper",
			"Stone Pine",
			"Dragon Tree",
			"Rock Rose",
			"Agave",
			"Lavender",
			"Feather Grass",
			"Meadow Grass",
			"Poppy",
			"Tussock Grass"
		};
		constexpr std::array<std::string_view, 8> DRY_TROPICAL{
			"Bottle Tree",
			"Baobab",
			"Flame Tree",
			"Thorn Bush",
			"Red Oat Grass",
			"Feather Grass",
			"Meadow Grass",
			"Tussock Grass"
		};
		constexpr std::array<std::string_view, 14> RAIN_FOREST{
			"Kapok",
			"Meranti",
			"Mahogany",
			"Strangler Fig",
			"Tree Fern",
			"Elephant Ear",
			"Fern",
			"Sword Fern",
			"Prayer Plant",
			"Carpet Fern",
			"Leaf Litter",
			"Fallen Log",
			"Red Ginger",
			"Coltsfoot"
		};
		constexpr std::array<std::string_view, 12> TEMPERATE_RAIN{
			"Redwood",
			"Hemlock",
			"Bigleaf Maple",
			"Sword Fern",
			"Fallen Log",
			"Fern",
			"Carpet Fern",
			"Leaf Litter",
			"Moss",
			"Coltsfoot",
			"Short Grass",
			"Fly Agaric"
		};
		constexpr std::array<std::string_view, 9> TUNDRA{
			"Wind Spruce",
			"Dwarf Willow",
			"Dwarf Birch",
			"Heather",
			"Cotton Grass",
			"Reindeer Lichen",
			"Moss",
			"Sedge",
			"Short Grass"
		};
		constexpr std::array<std::string_view, 6> DESERT_PLANET{
			"Saguaro", "Joshua Tree", "Quiver Tree", "Golden Barrel", "Agave", "Feather Grass"
		};
		constexpr std::array<std::string_view, 16> MEADOW_PLANET{
			"Oak",
			"Birch",
			"Hazel",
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
			"Moss",
			"Tussock Grass"
		};
		constexpr std::array<std::string_view, 8> SAVANNA_PLANET{
			"Umbrella Thorn",
			"Acacia",
			"Baobab",
			"Thorn Bush",
			"Red Oat Grass",
			"Feather Grass",
			"Meadow Grass",
			"Tussock Grass"
		};
		constexpr std::array<std::string_view, 9> TROPICAL_PLANET{
			"Palm",
			"Mangrove",
			"Screw Pine",
			"Elephant Ear",
			"Fern",
			"Meadow Grass",
			"Short Grass",
			"Bulrush",
			"Tussock Grass"
		};
		constexpr std::array<std::string_view, 11> WETLAND_PLANET{
			"Swamp Cypress",
			"Willow",
			"Birch",
			"Bulrush",
			"Marsh Sedge",
			"Sedge",
			"Meadow Grass",
			"Buttercup",
			"Fern",
			"Moss",
			"Tussock Grass"
		};

		constexpr std::array BIOMES{
			Biome{
				"Boreal Forest", "Spruce, pine and birch over heather, fern and moss.", BOREAL, BOREAL_PLANET
			},
			Biome{"Cold Steppe", "Short pale grass with a lone low tree.", COLD_STEPPE, COLD_STEPPE},
			Biome{"Desert", "Cactus and agave with sparse dry grass.", DESERT, DESERT_PLANET},
			Biome{"Dry Scrub", "Low crooked trees and bushes on pale earth.", DRY_SCRUB, DRY_SCRUB},
			Biome{
				"Dry Tropical Forest",
				"Light crowns and swollen trunks over tall grass.",
				DRY_TROPICAL,
				DRY_TROPICAL
			},
			Biome{"Ice", "Bare ice, where nothing grows.", {}, {}},
			Biome{"Meadow", "Grasses, flowers and moss with no trees.", MEADOW, MEADOW_PLANET},
			Biome{
				"Rain Forest",
				"Tall trunks on roots like walls under a closed roof.",
				RAIN_FOREST,
				RAIN_FOREST
			},
			Biome{"Savanna", "Scattered acacia over tall dry grass.", SAVANNA, SAVANNA_PLANET},
			Biome{
				"Temperate Forest",
				"Broadleaf wood that opens into meadow where it is dry.",
				TEMPERATE,
				TEMPERATE_PLANET
			},
			Biome{
				"Temperate Rain Forest",
				"Very tall trees with moss on them over fern.",
				TEMPERATE_RAIN,
				TEMPERATE_RAIN
			},
			Biome{"Tropical Shore", "Palms, ferns and lush grass.", TROPICAL, TROPICAL_PLANET},
			Biome{"Tundra", "Heather and moss with trees bent by the wind.", TUNDRA, TUNDRA},
			Biome{"Wetland", "Willow and birch among reeds and sedge.", WETLAND, WETLAND_PLANET},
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
