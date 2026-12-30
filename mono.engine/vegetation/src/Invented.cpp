#include "Seeds.hpp"

#include <engine/vegetation/Biomes.hpp>
#include <engine/vegetation/Invented.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <string>
#include <vector>

namespace engine::vegetation {

	namespace {
		using core::Color3;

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
		// Species of one stand.
		constexpr uint32_t STAND = 6;

		struct Range {
			float Low = 0.0f;
			float High = 0.0f;
			float At(float share) const {
				return Low + (High - Low) * share;
			}
		};

		// A way to grow. It starts from the species that shows it best, whose numbers are known to
		// look right together, and moves those the habit leaves open.
		struct Habit {
			std::string_view From;
			// Its height as a share of what the biome's trees have. Of what is no tree, times the
			// height it starts from.
			Range Tall{0.8f, 1.1f};
			// Its reach as a share of its height. Zero keeps the shape it starts from.
			Range Wide;
			// What it changes besides, a range for each field.
			struct Change {
				float SpeciesRecipe::*Field;
				Range Values;
			};
			std::array<Change, 6> Changes{};
		};
		using R = SpeciesRecipe;

		constexpr Habit SPIRE{
			"Spruce",
			{0.85f, 1.15f},
			{0.13f, 0.22f},
			{{{&R::BareStem, {0.04f, 0.26f}},
			  {&R::BranchDroop, {0.05f, 0.45f}},
			  {&R::BranchAngleLow, {84.0f, 106.0f}},
			  {&R::TwigDroop, {0.05f, 0.5f}},
			  {&R::LeafDroop, {0.1f, 0.6f}}}}
		};
		constexpr Habit CANDLE{
			"Juniper",
			{0.6f, 1.0f},
			{0.13f, 0.21f},
			{{{&R::BareStem, {0.03f, 0.16f}},
			  {&R::BranchAngleLow, {40.0f, 62.0f}},
			  {&R::Crook, {0.1f, 0.4f}}}}
		};
		constexpr Habit DOME{
			"Beech",
			{0.8f, 1.1f},
			{0.24f, 0.38f},
			{{{&R::BareStem, {0.16f, 0.42f}},
			  {&R::BranchAngleLow, {58.0f, 88.0f}},
			  {&R::BranchAngleHigh, {16.0f, 40.0f}},
			  {&R::Crook, {0.12f, 0.45f}},
			  {&R::LeafDroop, {0.1f, 0.6f}}}}
		};
		constexpr Habit BROAD{
			"Oak",
			{0.65f, 0.95f},
			{0.38f, 0.56f},
			{{{&R::BareStem, {0.14f, 0.32f}},
			  {&R::BranchAngleLow, {70.0f, 92.0f}},
			  {&R::Crook, {0.3f, 0.65f}},
			  {&R::Lean, {2.0f, 10.0f}}}}
		};
		constexpr Habit WEEPING{
			"Willow",
			{0.6f, 0.9f},
			{0.36f, 0.5f},
			{{{&R::BareStem, {0.16f, 0.34f}}, {&R::TwigDroop, {0.7f, 1.0f}}, {&R::Crook, {0.2f, 0.5f}}}}
		};
		constexpr Habit CLUMP{
			"Bigleaf Maple",
			{0.55f, 0.8f},
			{0.4f, 0.55f},
			{{{&R::Stems, {3.0f, 5.9f}}, {&R::Lean, {24.0f, 42.0f}}, {&R::BareStem, {0.16f, 0.36f}}}}
		};
		constexpr Habit LAYERS{
			"Umbrella Thorn",
			{0.7f, 1.05f},
			{0.55f, 0.82f},
			{{{&R::Forks, {1.6f, 3.4f}},
			  {&R::Flatness, {0.65f, 1.0f}},
			  {&R::BareStem, {0.16f, 0.4f}},
			  {&R::Crook, {0.2f, 0.5f}},
			  {&R::Lean, {3.0f, 14.0f}}}}
		};
		// Whorls of level boughs with air between them.
		constexpr Habit PAGODA{
			"Beech",
			{0.7f, 1.05f},
			{0.3f, 0.44f},
			{{{&R::Flatness, {0.55f, 0.9f}},
			  {&R::Whorl, {4.6f, 6.4f}},
			  {&R::BranchAngleLow, {84.0f, 94.0f}},
			  {&R::BranchAngleHigh, {58.0f, 80.0f}},
			  {&R::BareStem, {0.2f, 0.36f}},
			  {&R::BranchCount, {18.0f, 32.0f}}}}
		};
		constexpr Habit PARASOL{
			"Stone Pine",
			{0.8f, 1.1f},
			{0.34f, 0.48f},
			{{{&R::BareStem, {0.45f, 0.66f}},
			  {&R::ForkWays, {2.6f, 4.4f}},
			  {&R::Flatness, {0.1f, 0.6f}},
			  {&R::Lean, {2.0f, 12.0f}}}}
		};
		constexpr Habit TUFTS{
			"Dragon Tree",
			{0.6f, 1.0f},
			{0.34f, 0.56f},
			{{{&R::Forks, {2.6f, 5.4f}},
			  {&R::BareStem, {0.24f, 0.5f}},
			  {&R::Crook, {0.08f, 0.4f}},
			  {&R::LightSeeking, {0.1f, 0.45f}},
			  {&R::LeafWidth, {0.06f, 0.14f}},
			  {&R::LeafDroop, {0.0f, 0.5f}}}}
		};
		constexpr Habit PALM{
			"Palm",
			{0.6f, 1.05f},
			{},
			{{{&R::Lean, {2.0f, 20.0f}},
			  {&R::LeafCount, {18.0f, 28.0f}},
			  {&R::LeafDroop, {0.25f, 0.65f}},
			  {&R::RootFlare, {0.4f, 1.2f}}}}
		};
		constexpr Habit LOW_PALM{
			"Palm",
			{0.3f, 0.5f},
			{},
			{{{&R::Lean, {2.0f, 12.0f}}, {&R::LeafCount, {18.0f, 28.0f}}, {&R::LeafDroop, {0.3f, 0.65f}}}}
		};
		constexpr Habit TOWER{
			"Kapok",
			{0.9f, 1.15f},
			{0.22f, 0.32f},
			{{{&R::BareStem, {0.55f, 0.7f}},
			  {&R::RootCount, {4.0f, 9.4f}},
			  {&R::RootHeight, {0.08f, 0.18f}},
			  {&R::ForkWays, {2.6f, 4.4f}},
			  {&R::Flatness, {0.1f, 0.7f}}}}
		};
		// A bare stem longer than its crown is deep looks like a ball on a stick.
		constexpr Habit PILLAR{
			"Meranti",
			{0.7f, 1.0f},
			{0.25f, 0.36f},
			{{{&R::BareStem, {0.28f, 0.44f}}, {&R::RootHeight, {0.05f, 0.12f}}, {&R::ForkWays, {2.0f, 4.4f}}}}
		};
		constexpr Habit STILTS{
			"Mangrove",
			{0.5f, 0.8f},
			{0.36f, 0.5f},
			{{{&R::RootCount, {6.0f, 11.4f}},
			  {&R::RootHeight, {0.24f, 0.44f}},
			  {&R::BareStem, {0.4f, 0.5f}},
			  {&R::Crook, {0.2f, 0.55f}}}}
		};
		constexpr Habit BARREL{
			"Baobab",
			{0.8f, 1.1f},
			{0.38f, 0.54f},
			{{{&R::Swell, {0.7f, 1.5f}},
			  {&R::SwellHeight, {0.0f, 0.45f}},
			  {&R::BareStem, {0.4f, 0.6f}},
			  {&R::ForkWays, {2.6f, 4.4f}}}}
		};
		constexpr Habit BOTTLE{
			"Bottle Tree",
			{0.7f, 1.05f},
			{0.28f, 0.42f},
			{{{&R::Swell, {1.2f, 2.8f}}, {&R::SwellHeight, {0.15f, 0.5f}}, {&R::BareStem, {0.38f, 0.56f}}}}
		};
		constexpr Habit FEATHER{
			"Swamp Cypress",
			{0.8f, 1.1f},
			{0.18f, 0.28f},
			{{{&R::RootCount, {6.0f, 12.0f}},
			  {&R::RootReach, {1.6f, 2.8f}},
			  {&R::BareStem, {0.18f, 0.4f}},
			  {&R::TwigDroop, {0.1f, 0.7f}}}}
		};
		constexpr Habit BENT{
			"Wind Spruce",
			{0.8f, 1.1f},
			{0.4f, 0.6f},
			{{{&R::WindLean, {0.6f, 1.0f}}, {&R::BareStem, {0.02f, 0.2f}}, {&R::Crook, {0.2f, 0.6f}}}}
		};
		constexpr Habit CANDELABRA{
			"Saguaro",
			{0.7f, 1.1f},
			{},
			{{{&R::BranchCount, {0.0f, 7.4f}}, {&R::Ribs, {8.0f, 20.0f}}, {&R::Lean, {0.0f, 5.0f}}}}
		};
		constexpr Habit SPIKES{
			"Joshua Tree",
			{0.6f, 1.0f},
			{0.3f, 0.48f},
			{{{&R::Forks, {1.6f, 4.4f}},
			  {&R::BareStem, {0.2f, 0.46f}},
			  {&R::Swell, {0.0f, 0.7f}},
			  {&R::LeafDroop, {0.0f, 0.4f}}}}
		};

		constexpr Range LOW{0.75f, 1.35f};
		constexpr Habit BUSH{"Hazel", LOW, {0.4f, 0.62f}, {{{&R::Stems, {4.0f, 9.4f}}}}};
		constexpr Habit CUSHION{"Gorse", LOW, {0.45f, 0.75f}, {{{&R::Crook, {0.3f, 0.7f}}}}};
		constexpr Habit THORNS{"Thorn Bush", LOW, {0.45f, 0.7f}, {{{&R::Crook, {0.5f, 0.95f}}}}};
		constexpr Habit SILVER{"Sagebrush", LOW, {0.5f, 0.75f}, {{{&R::Lean, {30.0f, 52.0f}}}}};
		constexpr Habit DWARF{"Dwarf Willow", LOW, {0.6f, 0.85f}, {{{&R::Lean, {28.0f, 44.0f}}}}};
		constexpr Habit ROSE{"Rock Rose", LOW, {0.5f, 0.7f}, {{{&R::Stems, {5.0f, 10.0f}}}}};
		constexpr Habit CROZIER{"Tree Fern", {0.6f, 1.3f}, {}, {{{&R::LeafDroop, {0.35f, 0.6f}}}}};
		constexpr Habit PLATES{"Elephant Ear", LOW, {}, {{{&R::BladeCount, {8.0f, 15.0f}}}}};
		constexpr Habit KEG{"Barrel Cactus", {0.7f, 1.6f}, {}, {{{&R::Ribs, {10.0f, 22.0f}}}}};
		constexpr Habit SWORDS{"Agave", {0.7f, 1.5f}, {}, {{{&R::BladeBend, {0.05f, 0.4f}}}}};

		constexpr Habit TURF{"Meadow Grass", LOW, {}, {{{&R::BladeBend, {0.3f, 0.8f}}}}};
		constexpr Habit PLUMES{"Feather Grass", LOW, {}, {{{&R::BladeBend, {0.3f, 0.75f}}}}};
		constexpr Habit OATS{"Red Oat Grass", LOW, {}, {{{&R::SeedHead, {0.05f, 0.22f}}}}};
		constexpr Habit HASSOCK{"Steppe Fescue", LOW, {}, {{{&R::BladeBend, {0.35f, 0.75f}}}}};
		constexpr Habit SEDGE{"Sedge", LOW, {}, {{{&R::BladeBend, {0.25f, 0.7f}}}}};
		constexpr Habit REED{"Bulrush", LOW, {}, {{{&R::BladeBend, {0.05f, 0.35f}}}}};
		constexpr Habit FERN{"Fern", LOW, {}, {{{&R::LeafDroop, {0.3f, 0.7f}}}}};
		constexpr Habit SHUTTLE{"Sword Fern", LOW, {}, {{{&R::LeafDroop, {0.3f, 0.7f}}}}};
		constexpr Habit MOSS{"Moss", {0.7f, 1.5f}, {}, {}};
		constexpr Habit LICHEN{"Reindeer Lichen", {0.7f, 1.5f}, {}, {}};
		constexpr Habit STARS{
			"Daisy", LOW, {}, {{{&R::PetalCount, {4.0f, 14.0f}}, {&R::PetalCup, {0.0f, 40.0f}}}}
		};
		constexpr Habit CUPS{
			"Poppy", LOW, {}, {{{&R::PetalCount, {4.0f, 8.0f}}, {&R::PetalCup, {20.0f, 46.0f}}}}
		};
		constexpr Habit CANDLES{"Lupin", LOW, {}, {{{&R::FlowerSpike, {0.36f, 0.52f}}}}};
		constexpr Habit WOOL{"Cotton Grass", LOW, {}, {}};

		// A habit and how often a biome has it.
		struct Share {
			const Habit *Way = nullptr;
			float Weight = 0.0f;
		};

		// What a biome lets a species be.
		struct Climate {
			std::string_view Name;
			// How many of a stand are trees and shrubs. The others cover the ground.
			uint32_t Trees;
			uint32_t Shrubs;
			// Metres a tree grows to.
			Range Height;
			// Where on `LEAVES` its leaves are.
			Range Leaf;
			// How often a tree of broad leaves keeps them.
			float Evergreen;
			// Where all is right for it. It dies this much beyond.
			Range Temperature;
			Range Moisture;
			std::array<Share, 8> Canopy{};
			std::array<Share, 5> Understory{};
			std::array<Share, 6> Ground{};
		};
		constexpr float COLDER = 6.0f, DRIER = 0.12f;

		constexpr std::array CLIMATES{
			Climate{
				"Tundra",
				1,
				3,
				{2.2f, 4.2f},
				{0.1f, 0.8f},
				0.5f,
				{-12.0f, -2.0f},
				{0.2f, 1.0f},
				{{{&BENT, 1.6f}, {&CLUMP, 0.8f}, {&CANDLE, 0.8f}, {&BROAD, 0.8f}, {&PARASOL, 0.7f}}},
				{{{&DWARF, 3.0f}, {&CUSHION, 1.0f}, {&SILVER, 1.0f}}},
				{{{&LICHEN, 2.0f}, {&MOSS, 1.5f}, {&WOOL, 1.0f}, {&HASSOCK, 1.0f}, {&STARS, 0.7f}}},
			},
			Climate{
				"Boreal Forest",
				3,
				1,
				{9.0f, 21.0f},
				{0.1f, 0.55f},
				0.1f,
				{-4.0f, 6.0f},
				{0.3f, 1.0f},
				{{{&SPIRE, 4.0f}, {&CANDLE, 1.5f}, {&DOME, 1.0f}, {&PARASOL, 0.6f}, {&FEATHER, 0.8f}}},
				{{{&BUSH, 1.0f}, {&DWARF, 1.0f}, {&CUSHION, 0.7f}}},
				{{{&MOSS, 2.0f}, {&FERN, 1.5f}, {&SEDGE, 1.0f}, {&STARS, 0.5f}, {&LICHEN, 0.6f}}},
			},
			Climate{
				"Cold Steppe",
				1,
				2,
				{4.0f, 7.5f},
				{0.45f, 1.0f},
				0.2f,
				{-2.0f, 10.0f},
				{0.12f, 0.35f},
				{{{&BROAD, 1.5f},
				  {&CANDLE, 1.0f},
				  {&LAYERS, 0.6f},
				  {&BENT, 0.5f},
				  {&CLUMP, 0.8f},
				  {&PARASOL, 0.5f}}},
				{{{&SILVER, 2.0f}, {&THORNS, 1.0f}, {&CUSHION, 1.0f}}},
				{{{&HASSOCK, 2.5f}, {&PLUMES, 2.0f}, {&OATS, 1.0f}, {&STARS, 0.7f}, {&CANDLES, 0.5f}}},
			},
			Climate{
				"Temperate Forest",
				3,
				1,
				{11.0f, 21.0f},
				{0.25f, 0.75f},
				0.12f,
				{6.0f, 18.0f},
				{0.4f, 0.75f},
				{{{&DOME, 2.5f},
				  {&BROAD, 2.5f},
				  {&SPIRE, 1.0f},
				  {&CLUMP, 1.0f},
				  {&PAGODA, 0.6f},
				  {&WEEPING, 0.6f},
				  {&CANDLE, 0.5f}}},
				{{{&BUSH, 2.0f}, {&ROSE, 1.0f}, {&THORNS, 0.5f}}},
				{{{&FERN, 1.5f},
				  {&TURF, 1.5f},
				  {&MOSS, 1.0f},
				  {&STARS, 1.0f},
				  {&CUPS, 0.6f},
				  {&CANDLES, 0.6f}}},
			},
			Climate{
				"Temperate Rain Forest",
				3,
				1,
				{22.0f, 46.0f},
				{0.1f, 0.55f},
				0.6f,
				{6.0f, 18.0f},
				{0.75f, 1.0f},
				{{{&SPIRE, 3.0f},
				  {&CLUMP, 2.0f},
				  {&FEATHER, 1.5f},
				  {&PAGODA, 1.0f},
				  {&TOWER, 0.8f},
				  {&DOME, 0.8f}}},
				{{{&CROZIER, 1.5f}, {&BUSH, 1.0f}, {&PLATES, 0.6f}}},
				{{{&SHUTTLE, 2.0f}, {&FERN, 1.5f}, {&MOSS, 1.5f}}},
			},
			Climate{
				"Meadow",
				1,
				2,
				{7.0f, 14.0f},
				{0.35f, 0.8f},
				0.1f,
				{5.0f, 20.0f},
				{0.25f, 0.45f},
				{{{&BROAD, 2.0f}, {&DOME, 1.0f}, {&CANDLE, 0.8f}, {&CLUMP, 0.8f}}},
				{{{&BUSH, 1.5f}, {&ROSE, 1.5f}, {&THORNS, 0.7f}}},
				{{{&TURF, 2.5f},
				  {&PLUMES, 1.0f},
				  {&STARS, 1.5f},
				  {&CUPS, 1.5f},
				  {&CANDLES, 1.0f},
				  {&OATS, 0.7f}}},
			},
			Climate{
				"Dry Scrub",
				2,
				2,
				{3.6f, 9.5f},
				{0.0f, 1.0f},
				0.9f,
				{14.0f, 24.0f},
				{0.2f, 0.45f},
				{{{&PARASOL, 1.5f},
				  {&CANDLE, 1.5f},
				  {&TUFTS, 1.5f},
				  {&BROAD, 1.2f},
				  {&CLUMP, 0.8f},
				  {&LAYERS, 0.7f}}},
				{{{&ROSE, 1.5f}, {&SILVER, 1.0f}, {&CUSHION, 1.0f}, {&THORNS, 1.0f}, {&SWORDS, 0.6f}}},
				{{{&HASSOCK, 1.5f}, {&PLUMES, 1.5f}, {&CANDLES, 1.0f}, {&CUPS, 0.8f}, {&OATS, 0.8f}}},
			},
			Climate{
				"Desert",
				2,
				2,
				{3.2f, 6.8f},
				{0.0f, 0.9f},
				1.0f,
				{10.0f, 40.0f},
				{0.0f, 0.15f},
				{{{&CANDELABRA, 2.0f}, {&SPIKES, 2.0f}, {&BOTTLE, 0.8f}, {&BARREL, 0.6f}}},
				{{{&KEG, 1.5f}, {&SWORDS, 1.5f}, {&THORNS, 1.0f}, {&SILVER, 0.6f}}},
				{{{&HASSOCK, 1.5f}, {&PLUMES, 1.5f}, {&OATS, 0.8f}}},
			},
			Climate{
				"Savanna",
				2,
				1,
				{6.0f, 13.0f},
				{0.4f, 1.0f},
				0.4f,
				{20.0f, 38.0f},
				{0.15f, 0.45f},
				{{{&LAYERS, 3.0f},
				  {&BARREL, 1.2f},
				  {&PARASOL, 0.8f},
				  {&PAGODA, 0.7f},
				  {&PALM, 0.6f},
				  {&TUFTS, 0.5f}}},
				{{{&THORNS, 2.0f}, {&SILVER, 0.8f}, {&ROSE, 0.6f}}},
				{{{&OATS, 2.5f}, {&PLUMES, 1.5f}, {&TURF, 1.0f}, {&HASSOCK, 0.6f}}},
			},
			Climate{
				"Dry Tropical Forest",
				3,
				1,
				{8.0f, 15.0f},
				{0.3f, 0.85f},
				0.3f,
				{20.0f, 36.0f},
				{0.4f, 0.7f},
				{{{&BOTTLE, 2.0f},
				  {&BARREL, 1.2f},
				  {&LAYERS, 1.5f},
				  {&DOME, 1.0f},
				  {&PAGODA, 1.2f},
				  {&CLUMP, 0.6f}}},
				{{{&THORNS, 1.5f}, {&BUSH, 1.0f}, {&SWORDS, 0.5f}}},
				{{{&OATS, 1.5f}, {&PLUMES, 1.0f}, {&TURF, 1.0f}, {&SHUTTLE, 0.7f}, {&CUPS, 0.5f}}},
			},
			Climate{
				"Rain Forest",
				3,
				2,
				{17.0f, 40.0f},
				{0.12f, 0.6f},
				1.0f,
				{20.0f, 34.0f},
				{0.7f, 1.0f},
				{{{&TOWER, 2.0f},
				  {&PILLAR, 2.0f},
				  {&STILTS, 1.2f},
				  {&PAGODA, 1.0f},
				  {&LAYERS, 0.6f},
				  {&LOW_PALM, 0.8f}}},
				{{{&CROZIER, 2.0f}, {&PLATES, 2.0f}, {&BUSH, 0.6f}}},
				{{{&SHUTTLE, 1.5f}, {&FERN, 1.5f}, {&MOSS, 0.8f}, {&CANDLES, 0.8f}}},
			},
			Climate{
				"Tropical Shore",
				3,
				1,
				{5.0f, 12.0f},
				{0.3f, 0.75f},
				1.0f,
				{20.0f, 36.0f},
				{0.55f, 1.0f},
				{{{&PALM, 2.5f}, {&STILTS, 2.0f}, {&TUFTS, 1.0f}, {&PAGODA, 0.8f}, {&BROAD, 0.5f}}},
				{{{&PLATES, 1.0f}, {&BUSH, 0.8f}, {&SWORDS, 0.5f}, {&CROZIER, 0.7f}}},
				{{{&TURF, 1.5f}, {&FERN, 1.0f}, {&REED, 1.0f}, {&CUPS, 0.5f}}},
			},
			Climate{
				"Wetland",
				2,
				1,
				{8.0f, 20.0f},
				{0.3f, 0.85f},
				0.1f,
				{4.0f, 28.0f},
				{0.7f, 1.0f},
				{{{&FEATHER, 2.0f}, {&WEEPING, 2.0f}, {&CLUMP, 1.0f}, {&STILTS, 0.8f}, {&DOME, 0.5f}}},
				{{{&BUSH, 1.5f}, {&DWARF, 0.7f}, {&PLATES, 0.7f}}},
				{{{&REED, 2.0f}, {&SEDGE, 2.0f}, {&TURF, 1.0f}, {&MOSS, 0.6f}, {&STARS, 0.7f}}},
			},
		};

		// Colours in linear light, so that no machine has to work out a power for them.
		//
		// Leaves from the grey green of what fears the sun through the dark of a deep wood to the
		// yellow green of new growth and the olive of what is short of water.
		constexpr std::array<Color3, 5> LEAVES{
			{{0.122f, 0.188f, 0.138f},
			 {0.032f, 0.089f, 0.032f},
			 {0.054f, 0.144f, 0.023f},
			 {0.15f, 0.231f, 0.032f},
			 {0.202f, 0.195f, 0.054f}}
		};
		constexpr std::array<Color3, 4> AUTUMNS{
			{{0.445f, 0.042f, 0.013f},
			 {0.617f, 0.188f, 0.018f},
			 {0.686f, 0.402f, 0.04f},
			 {0.305f, 0.162f, 0.048f}}
		};
		constexpr std::array<Color3, 6> BARKS{
			{{0.231f, 0.209f, 0.174f},
			 {0.117f, 0.076f, 0.048f},
			 {0.246f, 0.093f, 0.051f},
			 {0.552f, 0.503f, 0.413f},
			 {0.392f, 0.287f, 0.138f},
			 {0.054f, 0.04f, 0.03f}}
		};
		constexpr std::array<Color3, 7> PETALS{
			{{0.871f, 0.871f, 0.839f},
			 {0.855f, 0.604f, 0.045f},
			 {0.76f, 0.188f, 0.352f},
			 {0.552f, 0.021f, 0.019f},
			 {0.188f, 0.107f, 0.491f},
			 {0.107f, 0.188f, 0.617f},
			 {0.807f, 0.231f, 0.03f}}
		};
		// What stands in for green where nothing has to be like Earth.
		constexpr std::array<Color3, 7> PIGMENTS{
			{{0.305f, 0.021f, 0.045f},
			 {0.162f, 0.061f, 0.392f},
			 {0.021f, 0.156f, 0.352f},
			 {0.617f, 0.156f, 0.013f},
			 {0.6f, 0.61f, 0.5f},
			 {0.026f, 0.03f, 0.068f},
			 {0.552f, 0.102f, 0.305f}}
		};

		template <size_t N> Color3 Along(const std::array<Color3, N> &ramp, float share) {
			const float at = std::clamp(share, 0.0f, 1.0f) * static_cast<float>(N - 1);
			const auto low = std::min(static_cast<size_t>(at), N - 2);
			return ramp[low].Lerp(ramp[low + 1], at - static_cast<float>(low));
		}
		template <size_t N> const Color3 &OneOf(const std::array<Color3, N> &list, float share) {
			return list[std::min(static_cast<size_t>(share * static_cast<float>(N)), N - 1)];
		}

		// What all species of one world share, so that two worlds differ as a whole.
		struct World {
			explicit World(uint64_t seed) {
				Stream random(Combine(seed, 0x776f726c64ull));
				Hue = random.Signed() * 0.24f;
				Dark = random.Range(0.78f, 1.22f);
				Bark = random.Unit();
				Stout = random.Range(0.85f, 1.2f);
				Autumn = random.Unit();
				Pigment = OneOf(PIGMENTS, random.Unit());
				Second = OneOf(PIGMENTS, random.Unit());
			}
			float Hue, Dark, Bark, Stout, Autumn;
			Color3 Pigment, Second;
		};

		// The habit of place `index` in the order in which this world has those of a list: a likely
		// one tends to come early, and none comes twice before all have come once.
		const Habit *HabitAt(std::span<const Share> list, uint32_t index, const Stream &world) {
			std::vector<Share> left;
			for (const Share &share : list)
				if (share.Way != nullptr) left.push_back(share);
			Stream random = world.Fork(index / left.size());
			for (size_t skip = index % left.size();; --skip) {
				float all = 0.0f;
				for (const Share &share : left)
					all += share.Weight;
				float drawn = random.Unit() * all;
				size_t taken = 0;
				while (taken + 1 < left.size() && drawn >= left[taken].Weight)
					drawn -= left[taken++].Weight;
				if (skip == 0) return left[taken].Way;
				left.erase(left.begin() + static_cast<std::ptrdiff_t>(taken));
			}
		}

		void Paint(
			SpeciesRecipe &recipe,
			const Climate &climate,
			const World &world,
			float strangeness,
			Stream random
		) {
			const float hue = climate.Leaf.At(random.Unit()) + world.Hue;
			const float dark = world.Dark * random.Range(0.88f, 1.14f);
			// Lichen and what stores water is paler than leaves are.
			const bool pale = recipe.Form == PlantForm::Moss || recipe.Form == PlantForm::Cactus;
			Color3 leaf = Along(LEAVES, hue) * (dark * (pale ? 1.3f : 1.0f));
			Color3 bright = (leaf * random.Range(1.5f, 2.0f)).Lerp(Color3{0.45f, 0.5f, 0.12f}, 0.16f);
			Color3 autumn = Along(AUTUMNS, world.Autumn + random.Signed() * 0.3f);
			if (recipe.Evergreen > 0.5f) autumn = leaf.Lerp(autumn, 0.25f);
			Color3 bark = OneOf(BARKS, random.Unit()).Lerp(Along(BARKS, world.Bark), 0.45f);
			bark = bark * random.Range(0.85f, 1.15f);
			Color3 petal = OneOf(PETALS, random.Unit());

			// Strange leaves keep the light and the shade of green ones, so a wood of them has the
			// depth of any wood.
			const float odd = strangeness * random.Range(0.7f, 1.0f);
			const Color3 pigment = random.Unit() < 0.7f ? world.Pigment : world.Second;
			const float shade = random.Range(0.75f, 1.3f);
			leaf = leaf.Lerp(pigment * shade, odd);
			bright = bright.Lerp((pigment * (shade * 1.7f)).Lerp(Color3{0.5f, 0.45f, 0.4f}, 0.15f), odd);
			autumn = autumn.Lerp(world.Second, odd);
			bark = bark.Lerp((world.Second * 0.6f).Lerp(Color3{0.3f, 0.28f, 0.26f}, 0.4f), odd * 0.7f);
			petal = petal.Lerp(world.Second * 1.4f, odd * 0.7f);

			recipe.LeafColour = leaf;
			recipe.LeafAccent = bright;
			recipe.AutumnColour = autumn;
			recipe.PetalColour = petal;
			recipe.PetalAccent = petal.Lerp(Color3{0.85f, 0.82f, 0.8f}, random.Range(0.1f, 0.5f));
			recipe.CentreColour = OneOf(PETALS, random.Unit()).Lerp(Color3{0.6f, 0.4f, 0.06f}, 0.6f);
			if (recipe.Form == PlantForm::Cactus) bark = leaf;
			recipe.BarkColour = bark;
			recipe.BarkAccent = bark * random.Range(0.45f, 0.7f);
		}
	}

	uint32_t InventedSpeciesCount(std::string_view biome) {
		return std::ranges::find(CLIMATES, biome, &Climate::Name) == CLIMATES.end() ? 0 : STAND;
	}

	std::optional<SpeciesRecipe>
	InventSpecies(uint64_t seed, std::string_view biome, uint32_t number, float strangeness) {
		const auto *climate = std::ranges::find(CLIMATES, biome, &Climate::Name);
		if (climate == CLIMATES.end()) return std::nullopt;
		strangeness = strangeness >= 0.0f ? std::min(strangeness, 1.0f) : 0.0f;
		const World world(seed);
		const Stream stand(Combine(seed, HashText(biome)));

		const uint32_t round = number / STAND, place = number % STAND;
		const uint32_t shrubs = climate->Trees, ground = shrubs + climate->Shrubs;
		const bool tree = place < shrubs, shrub = !tree && place < ground;
		const Habit *const way =
			tree	? HabitAt(climate->Canopy, round * shrubs + place, stand.Fork(1))
			: shrub ? HabitAt(climate->Understory, round * climate->Shrubs + place - shrubs, stand.Fork(2))
					: HabitAt(climate->Ground, round * (STAND - ground) + place - ground, stand.Fork(3));
		const Habit &habit = *way;
		const SpeciesRecipe &from = *FindBuiltInSpecies(habit.From);
		SpeciesRecipe recipe = from;
		recipe.Layer = tree ? Stratum::Canopy : shrub ? Stratum::Understory : Stratum::Ground;
		Stream random = stand.Fork(number + 100);
		for (const Habit::Change &change : habit.Changes)
			if (change.Field != nullptr) recipe.*change.Field = change.Values.At(random.Unit());

		// Height comes first, and the rest follows from it.
		const float tall = habit.Tall.At(random.Unit());
		recipe.Height = tall * (tree ? climate->Height.At(random.Unit()) : from.Height);
		const float grown = recipe.Height / from.Height;
		recipe.Spread =
			habit.Wide.High > 0.0f ? recipe.Height * habit.Wide.At(random.Unit()) : from.Spread * grown;
		// What bends under its own weight has to be thicker by more than it is longer.
		// A palm adds no wood once it is up.
		const float thicker = recipe.Form == PlantForm::Palm ? std::sqrt(grown) : grown * std::sqrt(grown);
		recipe.StemRadius =
			from.StemRadius * thicker * (tree ? world.Stout * random.Range(0.85f, 1.15f) : 1.0f);
		// Roots spread as wide as the stem they hold is thick.
		if (recipe.RootCount > 0.0f)
			recipe.RootReach *= std::sqrt(grown) * std::sqrt(recipe.StemRadius / from.StemRadius);
		recipe.Sink = from.Sink * grown;
		if (recipe.Form == PlantForm::Tree || recipe.Form == PlantForm::Shrub) {
			// As much leaf for each part of the crown's outline as where it came from: on a tree half of it
			// as more leaves and half as larger ones, on a bush all as larger ones, for it has few.
			const float outline = (recipe.Spread * recipe.Height * (1.0f - recipe.BareStem)) /
								  (from.Spread * from.Height * (1.0f - from.BareStem));
			const float fuller = tree ? std::sqrt(outline) : 1.0f;
			const float finer = random.Range(0.85f, 1.15f);
			recipe.LeafCount = std::clamp(
				from.LeafCount * std::clamp(fuller, 0.6f, 1.5f) / (finer * finer), 900.0f, 7000.0f
			);
			recipe.LeafLength = from.LeafLength * std::clamp(std::sqrt(outline / fuller), 0.5f, 1.5f) * finer;
			// A spray of needles is a twig. On a low tree one as long as an arm makes a yucca of it.
			const float longest = 0.03f + 0.05f * recipe.Height;
			if (recipe.Leaf == LeafShape::Needle && recipe.LeafLength > longest) {
				const float shorter = recipe.LeafLength / longest;
				recipe.LeafCount = std::min(recipe.LeafCount * shorter * shorter, 7000.0f);
				recipe.LeafLength = longest;
			}
			if (recipe.BranchCount == from.BranchCount) recipe.BranchCount *= random.Range(0.85f, 1.2f);
		} else {
			recipe.LeafLength =
				from.LeafLength * grown * (recipe.Form == PlantForm::Palm ? random.Range(0.75f, 1.3f) : 1.0f);
			recipe.BladeWidth = from.BladeWidth * std::sqrt(grown) * random.Range(0.9f, 1.15f);
			recipe.PetalLength =
				from.PetalLength * random.Range(0.8f, recipe.FlowerSpike > 0.0f ? 1.1f : 1.35f);
		}
		recipe.Spacing = from.Spacing * (recipe.Spread / from.Spread) * random.Range(0.9f, 1.2f);
		recipe.PatchSize = from.PatchSize * random.Range(0.7f, 1.5f);
		if (tree && recipe.Leaf != LeafShape::Needle)
			recipe.Evergreen = random.Unit() < climate->Evergreen ? 1.0f : 0.0f;
		if (tree && climate->Moisture.Low > 0.65f)
			recipe.Moss = random.Range(0.2f, 0.9f);
		else
			recipe.Moss = 0.0f;
		recipe.BarkBanding = tree && recipe.Leaf != LeafShape::Needle && random.Unit() < 0.15f
								 ? random.Range(0.3f, 0.9f)
								 : 0.0f;

		const Range warm = climate->Temperature, wet = climate->Moisture;
		recipe.Temperature = {warm.Low - COLDER, warm.Low, warm.High, warm.High + COLDER};
		recipe.Moisture = {
			std::max(wet.Low - DRIER, 0.0f), wet.Low, wet.High, std::min(wet.High + DRIER, 1.0f)
		};
		// The biome has said already where water is, and only stilts stand in it.
		recipe.WaterDistance = habit.From == STILTS.From || habit.From == FEATHER.From
								   ? from.WaterDistance
								   : SpeciesRecipe{}.WaterDistance;
		if (tree) recipe.Fertility = {0.0f, 0.1f, 1.0f, 1.0f};

		Paint(recipe, *climate, world, strangeness, random.Fork(7));
		if (strangeness > 0.0f) {
			// Shapes no tree here has, out of the same numbers.
			Stream odd = random.Fork(8);
			const float far = strangeness * odd.Range(0.5f, 1.0f);
			if (recipe.Form == PlantForm::Tree) {
				recipe.Swell += far * odd.Range(0.0f, 1.6f);
				recipe.Crook += far * odd.Range(0.0f, 0.5f);
				recipe.BranchDroop += far * odd.Range(0.0f, 0.6f);
				if (odd.Unit() < 0.4f) recipe.Flatness += 0.65f * far * (1.0f - recipe.Flatness);
				recipe.Moss *= 1.0f - strangeness;
			}
			// The heads of a spike stand too close to grow much larger.
			recipe.PetalLength *= 1.0f + far * (recipe.FlowerSpike > 0.0f ? 0.2f : 1.0f);
			recipe.BladeBend += far * odd.Range(-0.3f, 0.4f);
			recipe.Translucency += far * 0.2f;
		}

		// One to one from numbers to names, in an order each world has for itself.
		const uint64_t order = core::math::noise::Mix(seed);
		const uint64_t shuffled =
			((static_cast<uint64_t>(climate - CLIMATES.begin()) * NAMED_NUMBERS + number) *
				 (order >> 32 | 1) +
			 (order & 0xffff)) %
			(HEADS.size() * TAILS.size());
		recipe.Name =
			std::string(HEADS[shuffled / TAILS.size()]) + std::string(TAILS[shuffled % TAILS.size()]);
		ClampSpecies(recipe);
		return recipe;
	}
}
