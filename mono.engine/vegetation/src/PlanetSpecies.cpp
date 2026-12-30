// The built-in species of the biomes that only a planet has, and those that came to the older ones for
// it: the tree line, steppe, scrub, rain forests and shores on stilts. `SpeciesLibrary.cpp` has the others.

#include "PlanetSpecies.hpp"

#include <algorithm>

namespace engine::vegetation {

	namespace {
		using core::Color3;

		// The last tree before the ice: low, and dead on the side the wind comes from.
		SpeciesRecipe WindSpruce(SpeciesRecipe r) {
			r.Name = "Wind Spruce";
			r.Height = 3.4f;
			r.Spread = 1.7f;
			r.StemRadius = 0.12f;
			r.BareStem = 0.05f;
			r.Lean = 4.0f;
			r.Crook = 0.3f;
			r.WindLean = 0.8f;
			r.BranchCount = 90.0f;
			r.BranchAngleLow = 92.0f;
			r.BranchAngleHigh = 50.0f;
			r.Whorl = 0.0f;
			r.TwigCount = 8.0f;
			r.TwigLength = 0.5f;
			r.LeafCount = 5200.0f;
			r.LeafLength = 0.2f;
			r.LeafColour = Color3::FromRGB(52, 74, 52);
			r.LeafAccent = Color3::FromRGB(96, 110, 70);
			r.Temperature = {-18.0f, -10.0f, -1.0f, 4.0f};
			r.Moisture = {0.1f, 0.25f, 1.0f, 1.0f};
			r.Spacing = 3.6f;
			r.PatchSize = 26.0f;
			r.PatchStrength = 0.85f;
			r.Abundance = 0.4f;
			r.Shade = 0.5f;
			r.Sink = 0.1f;
			return r;
		}

		SpeciesRecipe DwarfWillow(SpeciesRecipe r) {
			r.Name = "Dwarf Willow";
			r.SizeVariation = 0.45f;
			r.Height = 0.7f;
			r.Spread = 0.5f;
			r.Stems = 9.0f;
			r.StemRadius = 0.009f;
			r.Lean = 38.0f;
			r.Crook = 0.6f;
			r.BranchCount = 48.0f;
			r.LeafCount = 1300.0f;
			r.LeafLength = 0.07f;
			r.LeafWidth = 0.48f;
			r.LeafColour = Color3::FromRGB(112, 128, 84);
			r.LeafAccent = Color3::FromRGB(150, 162, 112);
			r.AutumnColour = Color3::FromRGB(196, 162, 60);
			r.Temperature = {-18.0f, -11.0f, 0.0f, 5.0f};
			r.Moisture = {0.15f, 0.3f, 1.0f, 1.0f};
			r.Light = {0.3f, 0.6f, 1.0f, 1.0f};
			r.Spacing = 1.1f;
			r.Abundance = 0.9f;
			r.Shade = 0.2f;
			return r;
		}

		SpeciesRecipe DwarfBirch(SpeciesRecipe r) {
			r.Name = "Dwarf Birch";
			r.SizeVariation = 0.45f;
			r.Height = 0.8f;
			r.Spread = 0.45f;
			r.Stems = 7.0f;
			r.StemRadius = 0.011f;
			r.Lean = 42.0f;
			r.Crook = 0.55f;
			r.BranchCount = 48.0f;
			r.LeafCount = 1300.0f;
			r.LeafLength = 0.06f;
			r.LeafWidth = 0.9f;
			r.BarkColour = Color3::FromRGB(110, 72, 56);
			r.BarkAccent = Color3::FromRGB(70, 46, 38);
			r.LeafColour = Color3::FromRGB(104, 110, 44);
			r.LeafAccent = Color3::FromRGB(143, 122, 48);
			r.AutumnColour = Color3::FromRGB(178, 58, 30);
			r.Temperature = {-16.0f, -9.0f, 1.0f, 6.0f};
			r.Moisture = {0.2f, 0.35f, 0.95f, 1.0f};
			r.Light = {0.3f, 0.6f, 1.0f, 1.0f};
			r.Spacing = 1.3f;
			r.Abundance = 0.8f;
			r.Shade = 0.25f;
			return r;
		}

		// White tufts of seed over a bog.
		SpeciesRecipe CottonGrass(SpeciesRecipe r) {
			r.Name = "Cotton Grass";
			r.Height = 0.34f;
			r.Spread = 0.2f;
			r.Stems = 5.0f;
			r.BladeCount = 14.0f;
			r.BladeWidth = 0.006f;
			r.BladeBend = 0.5f;
			r.FlowerCount = 5.0f;
			r.PetalCount = 18.0f;
			r.PetalLength = 0.026f;
			r.PetalWidth = 0.34f;
			r.PetalCup = 48.0f;
			r.PetalColour = Color3::FromRGB(244, 243, 236);
			r.PetalAccent = Color3::FromRGB(232, 230, 214);
			r.CentreColour = Color3::FromRGB(238, 236, 224);
			r.CentreSize = 0.5f;
			r.LeafColour = Color3::FromRGB(118, 120, 64);
			r.LeafAccent = Color3::FromRGB(168, 136, 80);
			r.BloomStart = 0.0f;
			r.BloomEnd = 0.6f;
			r.Temperature = {-18.0f, -11.0f, 2.0f, 8.0f};
			r.Moisture = {0.45f, 0.6f, 1.0f, 1.0f};
			r.Abundance = 1.3f;
			r.PatchSize = 9.0f;
			return r;
		}

		SpeciesRecipe ReindeerLichen(SpeciesRecipe r) {
			r.Name = "Reindeer Lichen";
			r.Height = 0.09f;
			r.Spread = 0.15f;
			r.Tufted = 1.0f;
			r.LeafColour = Color3::FromRGB(106, 114, 84);
			r.LeafAccent = Color3::FromRGB(134, 141, 108);
			r.AutumnColour = Color3::FromRGB(118, 120, 92);
			r.Temperature = {-24.0f, -14.0f, 0.0f, 6.0f};
			r.Moisture = {0.1f, 0.2f, 0.8f, 1.0f};
			r.Light = {0.2f, 0.45f, 1.0f, 1.0f};
			r.Abundance = 2.4f;
			r.GroundTint = 0.3f;
			return r;
		}

		// Green tussocks on mud, from the water's edge to where meadow grass begins.
		SpeciesRecipe MarshSedge(SpeciesRecipe r) {
			r.Name = "Marsh Sedge";
			r.Height = 0.6f;
			r.Spread = 0.42f;
			r.BladeCount = 40.0f;
			r.BladeWidth = 0.011f;
			r.BladeBend = 0.7f;
			r.LeafColour = Color3::FromRGB(74, 104, 42);
			r.LeafAccent = Color3::FromRGB(132, 146, 66);
			r.Temperature = {-10.0f, -3.0f, 24.0f, 30.0f};
			r.Moisture = {0.4f, 0.6f, 1.0f, 1.0f};
			r.WaterDistance = {-0.2f, -0.05f, 1.2f, 2.6f};
			r.Abundance = 5.0f;
			r.PatchSize = 5.0f;
			r.PatchStrength = 0.55f;
			r.GroundTint = 0.25f;
			return r;
		}

		// Alone in the grass, bent a little by the wind.
		SpeciesRecipe SteppeElm(SpeciesRecipe r) {
			r.Name = "Steppe Elm";
			r.Crown = CrownShape::Round;
			r.Height = 5.6f;
			r.Spread = 3.3f;
			r.StemRadius = 0.2f;
			r.RootFlare = 0.6f;
			r.BareStem = 0.2f;
			r.Lean = 8.0f;
			r.Crook = 0.55f;
			r.WindLean = 0.3f;
			r.BranchCount = 34.0f;
			r.BranchAngleLow = 74.0f;
			r.BranchAngleHigh = 30.0f;
			r.TwigCount = 11.0f;
			r.LeafCount = 5600.0f;
			r.LeafLength = 0.25f;
			r.LeafWidth = 0.62f;
			r.LeafColour = Color3::FromRGB(98, 110, 56);
			r.LeafAccent = Color3::FromRGB(142, 148, 82);
			r.AutumnColour = Color3::FromRGB(196, 156, 66);
			r.Evergreen = 0.0f;
			r.Temperature = {-8.0f, -3.0f, 10.0f, 14.0f};
			r.Moisture = {0.08f, 0.14f, 0.35f, 0.44f};
			r.Spacing = 16.0f;
			r.PatchSize = 60.0f;
			r.PatchStrength = 0.7f;
			r.Abundance = 0.22f;
			r.Shade = 0.5f;
			return r;
		}

		SpeciesRecipe Sagebrush(SpeciesRecipe r) {
			r.Name = "Sagebrush";
			r.SizeVariation = 0.5f;
			r.Leaf = LeafShape::Ovate;
			r.Height = 0.85f;
			r.Spread = 0.5f;
			r.Stems = 9.0f;
			r.Lean = 46.0f;
			r.Crook = 0.6f;
			r.BranchCount = 54.0f;
			r.LeafCount = 1500.0f;
			r.LeafLength = 0.08f;
			r.LeafWidth = 0.34f;
			r.LeafColour = Color3::FromRGB(128, 138, 112);
			r.LeafAccent = Color3::FromRGB(168, 174, 146);
			r.AutumnColour = Color3::FromRGB(150, 146, 112);
			r.Temperature = {-10.0f, -4.0f, 14.0f, 22.0f};
			r.Moisture = {0.06f, 0.12f, 0.32f, 0.42f};
			r.Fertility = {0.0f, 0.0f, 0.8f, 1.0f};
			r.Spacing = 1.8f;
			r.Abundance = 0.4f;
			return r;
		}

		// Gorse that is green, for its yellow is all one sees of it from afar.
		SpeciesRecipe Broom(SpeciesRecipe r) {
			r.Name = "Broom";
			r.SizeVariation = 0.5f;
			r.LeafColour = Color3::FromRGB(58, 82, 38);
			r.LeafAccent = Color3::FromRGB(98, 108, 44);
			r.AutumnColour = Color3::FromRGB(104, 102, 50);
			r.Abundance = 0.2f;
			return r;
		}

		SpeciesRecipe SteppeFescue(SpeciesRecipe r) {
			r.Name = "Steppe Fescue";
			r.Height = 0.3f;
			r.Spread = 0.4f;
			r.BladeCount = 46.0f;
			r.BladeWidth = 0.0085f;
			r.BladeBend = 0.55f;
			r.LeafColour = Color3::FromRGB(150, 144, 86);
			r.LeafAccent = Color3::FromRGB(192, 178, 118);
			r.AutumnColour = Color3::FromRGB(196, 176, 118);
			r.Temperature = {-14.0f, -6.0f, 12.0f, 20.0f};
			r.Moisture = {0.05f, 0.12f, 0.36f, 0.5f};
			r.GroundTint = 0.3f;
			r.Abundance = 5.0f;
			return r;
		}

		// Few broad blades that lie over: seen from above one hides as much earth as five of the fine
		// grasses, for fewer triangles than one of them. It takes no more room than they do, or it would push
		// them out.
		SpeciesRecipe TussockGrass(SpeciesRecipe r) {
			r.Name = "Tussock Grass";
			r.Height = 0.48f;
			r.SizeVariation = 0.4f;
			r.Spread = 0.5f;
			r.BladeCount = 46.0f;
			r.BladeWidth = 0.028f;
			r.BladeBend = 0.95f;
			r.LeafColour = Color3::FromRGB(84, 98, 44);
			r.LeafAccent = Color3::FromRGB(108, 114, 54);
			r.Temperature = {-14.0f, -4.0f, 34.0f, 44.0f};
			r.Moisture = {0.12f, 0.26f, 1.0f, 1.0f};
			r.Light = {0.25f, 0.55f, 1.0f, 1.0f};
			r.PatchSize = 7.0f;
			r.PatchStrength = 0.35f;
			r.GroundTint = 0.7f;
			r.Abundance = 4.5f;
			return r;
		}

		SpeciesRecipe Redwood(SpeciesRecipe r) {
			r.Name = "Redwood";
			r.Crown = CrownShape::Cone;
			r.Height = 46.0f;
			r.Spread = 5.6f;
			r.StemRadius = 1.1f;
			r.RootFlare = 0.9f;
			r.BareStem = 0.45f;
			r.Lean = 1.0f;
			r.BarkColour = Color3::FromRGB(134, 84, 62);
			r.BarkAccent = Color3::FromRGB(86, 52, 40);
			r.Moss = 0.3f;
			r.BranchCount = 150.0f;
			r.BranchAngleLow = 108.0f;
			r.BranchAngleHigh = 48.0f;
			r.BranchDroop = 0.3f;
			r.LightSeeking = 0.25f;
			r.Whorl = 0.0f;
			r.TwigCount = 6.0f;
			r.TwigLength = 0.42f;
			r.LeafCount = 5600.0f;
			r.LeafLength = 1.45f;
			r.LeafWidth = 0.5f;
			r.LeafColour = Color3::FromRGB(54, 88, 50);
			r.LeafAccent = Color3::FromRGB(84, 112, 60);
			r.Temperature = {2.0f, 7.0f, 16.0f, 20.0f};
			r.Moisture = {0.62f, 0.76f, 1.0f, 1.0f};
			r.SizeVariation = 0.35f;
			r.Spacing = 6.0f;
			r.Abundance = 0.8f;
			r.Shade = 0.8f;
			r.Sink = 0.4f;
			r.Flexibility = 0.08f;
			return r;
		}

		// Boughs that hang under their own weight and moss on all of them.
		SpeciesRecipe Hemlock(SpeciesRecipe r) {
			r.Name = "Hemlock";
			r.Height = 29.0f;
			r.Spread = 5.4f;
			r.StemRadius = 0.46f;
			r.BareStem = 0.34f;
			r.BarkColour = Color3::FromRGB(96, 80, 68);
			r.BarkAccent = Color3::FromRGB(60, 50, 44);
			r.Moss = 0.55f;
			r.BranchCount = 120.0f;
			r.BranchAngleLow = 96.0f;
			r.BranchAngleHigh = 52.0f;
			r.BranchDroop = 0.5f;
			r.Whorl = 0.0f;
			r.TwigCount = 6.0f;
			r.TwigLength = 0.44f;
			r.TwigDroop = 0.55f;
			r.LeafCount = 5600.0f;
			r.LeafLength = 1.3f;
			r.LeafWidth = 0.5f;
			r.LeafDroop = 0.6f;
			r.LeafColour = Color3::FromRGB(60, 98, 50);
			r.LeafAccent = Color3::FromRGB(98, 126, 66);
			r.Temperature = {0.0f, 5.0f, 15.0f, 20.0f};
			r.Moisture = {0.6f, 0.74f, 1.0f, 1.0f};
			r.SizeVariation = 0.4f;
			r.Spacing = 4.6f;
			r.Sink = 0.3f;
			r.Flexibility = 0.14f;
			return r;
		}

		// Several stems from one foot, green with moss to the last twig.
		SpeciesRecipe BigleafMaple(SpeciesRecipe r) {
			r.Name = "Bigleaf Maple";
			r.Height = 16.0f;
			r.Spread = 7.2f;
			r.Stems = 3.0f;
			r.StemRadius = 0.36f;
			r.RootFlare = 0.9f;
			r.BareStem = 0.24f;
			r.Lean = 38.0f;
			r.Crook = 0.5f;
			r.Moss = 0.95f;
			r.BranchCount = 48.0f;
			r.BranchAngleLow = 74.0f;
			r.BranchAngleHigh = 26.0f;
			r.TwigCount = 9.0f;
			r.LeafCount = 5200.0f;
			r.LeafLength = 0.68f;
			r.LeafWidth = 0.8f;
			r.LeafColour = Color3::FromRGB(84, 122, 44);
			r.LeafAccent = Color3::FromRGB(144, 166, 72);
			r.AutumnColour = Color3::FromRGB(214, 160, 44);
			r.Temperature = {2.0f, 6.0f, 17.0f, 22.0f};
			r.Moisture = {0.6f, 0.74f, 1.0f, 1.0f};
			r.SizeVariation = 0.35f;
			r.Spacing = 5.6f;
			r.Abundance = 0.45f;
			r.Shade = 0.75f;
			r.CrownVariation = 0.6f;
			return r;
		}

		SpeciesRecipe SwordFern(SpeciesRecipe r) {
			r.Name = "Sword Fern";
			r.Height = 1.0f;
			r.Spread = 0.8f;
			r.LeafCount = 18.0f;
			r.LeafLength = 1.3f;
			r.LeafWidth = 0.24f;
			r.LeafDroop = 0.5f;
			r.LeafColour = Color3::FromRGB(48, 88, 36);
			r.LeafAccent = Color3::FromRGB(98, 134, 56);
			r.Evergreen = 1.0f;
			r.Temperature = {0.0f, 5.0f, 18.0f, 24.0f};
			r.Moisture = {0.58f, 0.7f, 1.0f, 1.0f};
			r.Light = {0.02f, 0.08f, 0.8f, 1.0f};
			r.Spacing = 1.1f;
			r.Abundance = 1.6f;
			return r;
		}

		SpeciesRecipe Olive(SpeciesRecipe r) {
			r.Name = "Olive";
			r.Leaf = LeafShape::Ovate;
			r.Height = 5.0f;
			r.Spread = 2.9f;
			r.StemRadius = 0.3f;
			r.RootFlare = 0.9f;
			r.BareStem = 0.2f;
			r.Lean = 12.0f;
			r.Crook = 0.7f;
			r.BarkColour = Color3::FromRGB(142, 134, 120);
			r.BarkAccent = Color3::FromRGB(88, 82, 72);
			r.Swell = 0.7f;
			r.SwellHeight = 0.0f;
			r.Forks = 2.0f;
			r.ForkWays = 3.0f;
			r.BranchCount = 45.0f;
			r.TwigCount = 6.0f;
			r.LeafCount = 5200.0f;
			r.LeafLength = 0.23f;
			r.LeafWidth = 0.42f;
			r.LeafColour = Color3::FromRGB(112, 124, 92);
			r.LeafAccent = Color3::FromRGB(160, 168, 134);
			r.AutumnColour = Color3::FromRGB(140, 142, 104);
			r.Evergreen = 1.0f;
			r.Translucency = 0.25f;
			r.Temperature = {9.0f, 13.0f, 25.0f, 31.0f};
			r.Moisture = {0.12f, 0.2f, 0.45f, 0.55f};
			r.Fertility = {0.0f, 0.1f, 1.0f, 1.0f};
			r.Spacing = 6.0f;
			r.Shade = 0.5f;
			r.Sink = 0.12f;
			return r;
		}

		SpeciesRecipe Juniper(SpeciesRecipe r) {
			r.Name = "Juniper";
			r.Crown = CrownShape::Cone;
			r.Height = 5.2f;
			r.Spread = 1.35f;
			r.StemRadius = 0.13f;
			r.BareStem = 0.04f;
			r.Lean = 7.0f;
			r.Crook = 0.3f;
			r.BranchCount = 110.0f;
			r.BranchAngleLow = 52.0f;
			r.BranchAngleHigh = 24.0f;
			r.BranchDroop = 0.0f;
			r.LightSeeking = 0.6f;
			r.Whorl = 0.0f;
			r.TwigCount = 5.0f;
			r.LeafCount = 3600.0f;
			r.LeafLength = 0.36f;
			r.LeafWidth = 0.5f;
			r.LeafDroop = 0.0f;
			r.LeafColour = Color3::FromRGB(58, 80, 56);
			r.LeafAccent = Color3::FromRGB(104, 122, 82);
			r.Temperature = {6.0f, 11.0f, 25.0f, 31.0f};
			r.Moisture = {0.1f, 0.18f, 0.45f, 0.58f};
			r.Light = {0.4f, 0.65f, 1.0f, 1.0f};
			r.Spacing = 3.4f;
			r.Shade = 0.4f;
			r.PatchSize = 30.0f;
			r.Abundance = 0.7f;
			r.Sink = 0.1f;
			return r;
		}

		SpeciesRecipe StonePine(SpeciesRecipe r) {
			r.Name = "Stone Pine";
			r.Height = 11.0f;
			r.Spread = 4.6f;
			r.StemRadius = 0.26f;
			r.BareStem = 0.62f;
			r.Lean = 7.0f;
			r.Crook = 0.2f;
			r.Forks = 1.0f;
			r.ForkWays = 4.0f;
			r.Flatness = 0.35f;
			r.BranchCount = 52.0f;
			r.BranchAngleLow = 80.0f;
			r.BranchAngleHigh = 46.0f;
			r.Whorl = 0.0f;
			r.TwigCount = 7.0f;
			r.LeafCount = 4600.0f;
			r.LeafLength = 0.5f;
			r.LeafColour = Color3::FromRGB(62, 94, 46);
			r.LeafAccent = Color3::FromRGB(112, 138, 68);
			r.Temperature = {9.0f, 13.0f, 24.0f, 30.0f};
			r.Moisture = {0.18f, 0.27f, 0.5f, 0.62f};
			r.Spacing = 7.0f;
			r.Abundance = 0.5f;
			r.Shade = 0.55f;
			return r;
		}

		// Young ones the size of a fist beside old ones up to the hip.
		SpeciesRecipe GoldenBarrel(SpeciesRecipe r) {
			r.Name = "Golden Barrel";
			r.Height = 0.75f;
			r.SizeVariation = 0.6f;
			r.Spread = 0.42f;
			r.StemRadius = 0.35f;
			r.Ribs = 22.0f;
			r.BarkColour = Color3::FromRGB(104, 122, 74);
			r.BarkAccent = Color3::FromRGB(168, 152, 92);
			r.PetalColour = Color3::FromRGB(226, 190, 62);
			r.PetalAccent = Color3::FromRGB(238, 214, 120);
			r.PatchSize = 24.0f;
			r.Abundance = 0.2f;
			return r;
		}

		// Forks again and again, with leaves only where it ends.
		SpeciesRecipe DragonTree(SpeciesRecipe r) {
			r.Name = "Dragon Tree";
			r.Form = PlantForm::Tree;
			r.Crown = CrownShape::Umbrella;
			r.Leaf = LeafShape::Ovate;
			r.Height = 6.4f;
			r.Spread = 3.4f;
			r.StemRadius = 0.42f;
			r.RootFlare = 0.5f;
			r.BareStem = 0.42f;
			r.Lean = 2.0f;
			r.Crook = 0.12f;
			r.LightSeeking = 0.2f;
			r.BarkColour = Color3::FromRGB(158, 144, 124);
			r.BarkAccent = Color3::FromRGB(112, 98, 82);
			r.Forks = 5.0f;
			r.ForkWays = 2.0f;
			r.BranchCount = 0.0f;
			r.Tufted = 1.0f;
			r.LeafCount = 2600.0f;
			r.LeafLength = 0.62f;
			r.LeafWidth = 0.075f;
			r.LeafDroop = 0.1f;
			r.LeafColour = Color3::FromRGB(84, 114, 78);
			r.LeafAccent = Color3::FromRGB(138, 158, 112);
			r.AutumnColour = Color3::FromRGB(150, 128, 84);
			r.Translucency = 0.2f;
			r.Temperature = {12.0f, 15.0f, 27.0f, 34.0f};
			r.Moisture = {0.1f, 0.18f, 0.42f, 0.52f};
			r.Spacing = 9.0f;
			r.Abundance = 0.2f;
			r.PatchStrength = 0.5f;
			r.Shade = 0.7f;
			r.Flexibility = 0.08f;
			r.Sink = 0.12f;
			return r;
		}

		SpeciesRecipe RockRose(SpeciesRecipe r) {
			r.Name = "Rock Rose";
			r.SizeVariation = 0.5f;
			r.Height = 1.0f;
			r.Spread = 0.6f;
			r.Stems = 8.0f;
			r.StemRadius = 0.016f;
			r.Lean = 46.0f;
			r.Crook = 0.55f;
			r.BranchCount = 48.0f;
			r.LeafCount = 1400.0f;
			r.LeafLength = 0.1f;
			r.LeafWidth = 0.42f;
			r.LeafColour = Color3::FromRGB(98, 110, 66);
			r.LeafAccent = Color3::FromRGB(146, 150, 98);
			r.AutumnColour = Color3::FromRGB(150, 132, 84);
			r.Evergreen = 1.0f;
			r.Temperature = {8.0f, 13.0f, 26.0f, 33.0f};
			r.Moisture = {0.1f, 0.18f, 0.45f, 0.56f};
			r.Light = {0.4f, 0.65f, 1.0f, 1.0f};
			r.Spacing = 1.75f;
			r.Abundance = 0.7f;
			return r;
		}

		SpeciesRecipe Lavender(SpeciesRecipe r) {
			r.Name = "Lavender";
			r.Height = 0.5f;
			r.Spread = 0.34f;
			r.Stems = 14.0f;
			r.StemRadius = 0.002f;
			r.Lean = 26.0f;
			r.BladeCount = 16.0f;
			r.BladeWidth = 0.007f;
			r.BladeBend = 0.4f;
			r.FlowerCount = 56.0f;
			r.FlowerSpike = 0.24f;
			r.PetalLength = 0.018f;
			r.PetalColour = Color3::FromRGB(118, 92, 178);
			r.PetalAccent = Color3::FromRGB(150, 120, 196);
			r.LeafColour = Color3::FromRGB(126, 138, 112);
			r.LeafAccent = Color3::FromRGB(164, 172, 144);
			r.Evergreen = 1.0f;
			r.Temperature = {9.0f, 13.0f, 25.0f, 31.0f};
			r.Moisture = {0.12f, 0.2f, 0.44f, 0.54f};
			r.Abundance = 0.9f;
			r.Spacing = 0.35f;
			r.BloomStart = 0.05f;
			r.BloomEnd = 0.6f;
			return r;
		}

		// A roof in a few flat layers on arms that part low.
		SpeciesRecipe UmbrellaThorn(SpeciesRecipe r) {
			r.Name = "Umbrella Thorn";
			r.Height = 8.0f;
			r.Spread = 6.4f;
			r.StemRadius = 0.27f;
			r.BareStem = 0.26f;
			r.Lean = 8.0f;
			r.Crook = 0.34f;
			r.Forks = 3.0f;
			r.ForkWays = 2.0f;
			r.Flatness = 1.0f;
			r.BranchCount = 56.0f;
			r.BranchAngleLow = 80.0f;
			r.BranchAngleHigh = 80.0f;
			r.LightSeeking = 0.1f;
			r.TwigCount = 9.0f;
			r.LeafCount = 5200.0f;
			r.LeafLength = 0.34f;
			r.LeafWidth = 0.5f;
			r.Spacing = 13.0f;
			r.Abundance = 0.7f;
			r.Moisture = {0.08f, 0.15f, 0.45f, 0.58f};
			r.Temperature = {15.0f, 20.0f, 36.0f, 45.0f};
			return r;
		}

		// A trunk that holds water, under a crown that looks like roots.
		SpeciesRecipe Baobab(SpeciesRecipe r) {
			r.Name = "Baobab";
			r.Leaf = LeafShape::Ovate;
			r.Height = 13.0f;
			r.Spread = 6.2f;
			r.StemRadius = 0.8f;
			r.RootFlare = 0.35f;
			r.BareStem = 0.56f;
			r.Lean = 2.0f;
			r.Crook = 0.4f;
			r.BarkColour = Color3::FromRGB(152, 134, 122);
			r.BarkAccent = Color3::FromRGB(112, 96, 88);
			r.Swell = 1.1f;
			r.SwellHeight = 0.3f;
			r.Forks = 2.0f;
			r.ForkWays = 4.0f;
			r.BranchCount = 48.0f;
			r.BranchAngleLow = 80.0f;
			r.BranchAngleHigh = 40.0f;
			r.TwigCount = 6.0f;
			r.LeafCount = 2400.0f;
			r.LeafLength = 0.5f;
			r.LeafWidth = 0.55f;
			r.LeafColour = Color3::FromRGB(92, 120, 48);
			r.LeafAccent = Color3::FromRGB(138, 154, 72);
			r.AutumnColour = Color3::FromRGB(170, 140, 66);
			r.Temperature = {17.0f, 21.0f, 38.0f, 46.0f};
			r.Moisture = {0.1f, 0.18f, 0.6f, 0.72f};
			r.Fertility = {0.0f, 0.05f, 1.0f, 1.0f};
			r.Spacing = 20.0f;
			r.Abundance = 0.16f;
			r.PatchStrength = 0.3f;
			r.Shade = 0.35f;
			r.Sink = 0.35f;
			r.Flexibility = 0.03f;
			return r;
		}

		SpeciesRecipe RedOatGrass(SpeciesRecipe r) {
			r.Name = "Red Oat Grass";
			r.Height = 1.0f;
			r.Spread = 0.42f;
			r.BladeCount = 30.0f;
			r.BladeWidth = 0.01f;
			r.BladeBend = 0.4f;
			r.SeedHead = 0.16f;
			r.LeafColour = Color3::FromRGB(168, 142, 72);
			r.LeafAccent = Color3::FromRGB(206, 164, 96);
			r.AutumnColour = Color3::FromRGB(190, 140, 82);
			r.PetalColour = Color3::FromRGB(150, 86, 54);
			r.PetalAccent = Color3::FromRGB(184, 122, 78);
			r.Temperature = {14.0f, 19.0f, 38.0f, 46.0f};
			r.Moisture = {0.1f, 0.17f, 0.6f, 0.72f};
			r.Light = {0.35f, 0.6f, 1.0f, 1.0f};
			r.Abundance = 3.4f;
			r.GroundTint = 0.15f;
			return r;
		}

		SpeciesRecipe JoshuaTree(SpeciesRecipe r) {
			r.Name = "Joshua Tree";
			r.Crown = CrownShape::Round;
			r.Height = 5.4f;
			r.Spread = 2.1f;
			r.StemRadius = 0.2f;
			r.RootFlare = 0.6f;
			r.BareStem = 0.3f;
			r.Lean = 8.0f;
			r.Crook = 0.4f;
			r.LightSeeking = 0.35f;
			r.BarkColour = Color3::FromRGB(126, 108, 86);
			r.BarkAccent = Color3::FromRGB(84, 70, 56);
			r.Forks = 4.0f;
			r.ForkWays = 2.0f;
			r.LeafCount = 1700.0f;
			r.LeafLength = 0.34f;
			r.LeafWidth = 0.1f;
			r.LeafDroop = 0.2f;
			r.LeafColour = Color3::FromRGB(104, 120, 70);
			r.LeafAccent = Color3::FromRGB(150, 158, 98);
			r.Temperature = {4.0f, 10.0f, 32.0f, 40.0f};
			r.Moisture = {0.0f, 0.02f, 0.15f, 0.22f};
			r.Spacing = 7.0f;
			r.Abundance = 0.6f;
			r.Shade = 0.2f;
			return r;
		}

		SpeciesRecipe QuiverTree(SpeciesRecipe r) {
			r.Name = "Quiver Tree";
			r.Height = 6.4f;
			r.Spread = 2.5f;
			r.StemRadius = 0.32f;
			r.RootFlare = 0.2f;
			r.BareStem = 0.46f;
			r.Lean = 4.0f;
			r.BarkColour = Color3::FromRGB(196, 168, 116);
			r.BarkAccent = Color3::FromRGB(144, 114, 76);
			r.Swell = 0.5f;
			r.SwellHeight = 0.0f;
			r.Forks = 4.0f;
			r.ForkWays = 2.0f;
			r.LeafCount = 1500.0f;
			r.LeafLength = 0.36f;
			r.LeafWidth = 0.13f;
			r.LeafColour = Color3::FromRGB(122, 142, 108);
			r.LeafAccent = Color3::FromRGB(164, 178, 136);
			r.Temperature = {11.0f, 16.0f, 38.0f, 46.0f};
			r.Moisture = {0.0f, 0.01f, 0.14f, 0.2f};
			r.Spacing = 9.0f;
			r.Abundance = 0.4f;
			r.Shade = 0.3f;
			return r;
		}

		SpeciesRecipe BottleTree(SpeciesRecipe r) {
			r.Name = "Bottle Tree";
			r.Height = 11.0f;
			r.Spread = 3.4f;
			r.StemRadius = 0.32f;
			r.RootFlare = 0.3f;
			r.BareStem = 0.52f;
			r.Lean = 3.0f;
			r.Crook = 0.25f;
			r.BarkColour = Color3::FromRGB(142, 136, 112);
			r.BarkAccent = Color3::FromRGB(100, 96, 74);
			r.Swell = 2.2f;
			r.SwellHeight = 0.36f;
			r.BranchCount = 30.0f;
			r.BranchAngleLow = 66.0f;
			r.BranchAngleHigh = 28.0f;
			r.TwigCount = 9.0f;
			r.LeafCount = 4200.0f;
			r.LeafLength = 0.46f;
			r.LeafWidth = 0.45f;
			r.LeafColour = Color3::FromRGB(116, 136, 58);
			r.LeafAccent = Color3::FromRGB(160, 172, 88);
			r.AutumnColour = Color3::FromRGB(188, 160, 66);
			r.Temperature = {17.0f, 21.0f, 36.0f, 44.0f};
			r.Moisture = {0.22f, 0.36f, 0.7f, 0.8f};
			r.Fertility = {0.0f, 0.05f, 1.0f, 1.0f};
			r.Spacing = 7.0f;
			r.Abundance = 0.8f;
			r.Shade = 0.45f;
			r.Sink = 0.2f;
			return r;
		}

		// Orange over green while it flowers.
		SpeciesRecipe FlameTree(SpeciesRecipe r) {
			r.Name = "Flame Tree";
			r.Height = 9.5f;
			r.Spread = 6.0f;
			r.StemRadius = 0.28f;
			r.BareStem = 0.3f;
			r.Forks = 2.0f;
			r.ForkWays = 3.0f;
			r.Flatness = 0.65f;
			r.BarkColour = Color3::FromRGB(150, 140, 126);
			r.BarkAccent = Color3::FromRGB(106, 98, 88);
			r.BranchCount = 54.0f;
			r.LeafCount = 4600.0f;
			r.LeafLength = 0.42f;
			r.LeafColour = Color3::FromRGB(86, 118, 42);
			r.LeafAccent = Color3::FromRGB(222, 82, 34);
			r.AutumnColour = Color3::FromRGB(176, 130, 60);
			r.Evergreen = 0.3f;
			r.Temperature = {17.0f, 21.0f, 34.0f, 42.0f};
			r.Moisture = {0.3f, 0.42f, 0.72f, 0.82f};
			r.Spacing = 9.0f;
			r.Abundance = 0.5f;
			r.Shade = 0.5f;
			return r;
		}

		SpeciesRecipe ThornBush(SpeciesRecipe r) {
			r.Name = "Thorn Bush";
			r.SizeVariation = 0.5f;
			r.Height = 1.9f;
			r.Spread = 1.0f;
			r.Stems = 6.0f;
			r.StemRadius = 0.03f;
			r.Lean = 44.0f;
			r.Crook = 0.8f;
			r.BranchCount = 48.0f;
			r.TwigCount = 4.0f;
			r.LeafCount = 1700.0f;
			r.LeafLength = 0.09f;
			r.LeafWidth = 0.55f;
			r.BarkColour = Color3::FromRGB(142, 124, 102);
			r.BarkAccent = Color3::FromRGB(96, 82, 66);
			r.LeafColour = Color3::FromRGB(112, 120, 58);
			r.LeafAccent = Color3::FromRGB(156, 154, 88);
			r.AutumnColour = Color3::FromRGB(168, 140, 78);
			r.Temperature = {14.0f, 19.0f, 38.0f, 46.0f};
			r.Moisture = {0.1f, 0.18f, 0.65f, 0.78f};
			r.Light = {0.25f, 0.5f, 1.0f, 1.0f};
			r.Spacing = 2.75f;
			r.Abundance = 0.5f;
			return r;
		}

		// Stands over the roof of the forest on roots like walls.
		SpeciesRecipe Kapok(SpeciesRecipe r) {
			r.Name = "Kapok";
			r.Leaf = LeafShape::Ovate;
			r.Crown = CrownShape::Umbrella;
			r.Height = 42.0f;
			r.Spread = 13.0f;
			r.StemRadius = 0.9f;
			r.RootFlare = 0.3f;
			r.BareStem = 0.66f;
			r.Lean = 1.0f;
			r.Crook = 0.14f;
			r.BarkColour = Color3::FromRGB(164, 156, 142);
			r.BarkAccent = Color3::FromRGB(118, 110, 98);
			r.RootCount = 7.0f;
			r.RootHeight = 0.14f;
			r.RootReach = 5.6f;
			r.RootWeb = 1.0f;
			r.Forks = 2.0f;
			r.ForkWays = 3.0f;
			r.Flatness = 0.4f;
			r.BranchCount = 72.0f;
			r.BranchAngleLow = 78.0f;
			r.BranchAngleHigh = 50.0f;
			r.TwigCount = 9.0f;
			r.LeafCount = 7000.0f;
			r.LeafLength = 1.05f;
			r.LeafWidth = 0.6f;
			r.LeafColour = Color3::FromRGB(62, 100, 40);
			r.LeafAccent = Color3::FromRGB(116, 142, 62);
			r.AutumnColour = Color3::FromRGB(140, 130, 58);
			r.Evergreen = 0.9f;
			r.Temperature = {18.0f, 22.0f, 34.0f, 40.0f};
			r.Moisture = {0.6f, 0.72f, 1.0f, 1.0f};
			r.Spacing = 15.0f;
			r.Abundance = 0.12f;
			r.Shade = 0.8f;
			r.Sink = 0.4f;
			r.Flexibility = 0.08f;
			r.CrownVariation = 0.6f;
			return r;
		}

		// A tall bare trunk that carries its share of a closed roof.
		SpeciesRecipe Meranti(SpeciesRecipe r) {
			r.Name = "Meranti";
			r.Height = 30.0f;
			r.Spread = 7.2f;
			r.StemRadius = 0.4f;
			r.RootFlare = 0.4f;
			r.BareStem = 0.56f;
			r.Lean = 2.0f;
			r.Crook = 0.14f;
			r.BarkColour = Color3::FromRGB(128, 110, 92);
			r.BarkAccent = Color3::FromRGB(88, 74, 62);
			r.Moss = 0.25f;
			r.RootCount = 5.0f;
			r.RootHeight = 0.1f;
			r.RootReach = 2.4f;
			r.RootWeb = 1.0f;
			r.BranchCount = 60.0f;
			r.BranchAngleLow = 76.0f;
			r.BranchAngleHigh = 24.0f;
			r.TwigCount = 11.0f;
			r.LeafCount = 6000.0f;
			r.LeafLength = 0.7f;
			r.LeafWidth = 0.62f;
			r.LeafColour = Color3::FromRGB(44, 82, 34);
			r.LeafAccent = Color3::FromRGB(98, 132, 56);
			r.AutumnColour = Color3::FromRGB(120, 120, 50);
			r.Evergreen = 1.0f;
			r.Temperature = {18.0f, 21.0f, 34.0f, 40.0f};
			r.Moisture = {0.58f, 0.7f, 1.0f, 1.0f};
			r.Fertility = {0.0f, 0.2f, 1.0f, 1.0f};
			r.SizeVariation = 0.4f;
			r.CrownVariation = 1.0f;
			r.Spacing = 4.1f;
			r.Abundance = 1.6f;
			r.Shade = 0.9f;
			r.Sink = 0.3f;
			r.Flexibility = 0.12f;
			r.Crown = CrownShape::Round;
			r.Forks = 1.0f;
			r.ForkWays = 3.0f;
			return r;
		}

		// The lower roof between the tall trunks: a wide crown of another green.
		SpeciesRecipe Mahogany(SpeciesRecipe r) {
			r.Name = "Mahogany";
			r.Height = 22.0f;
			r.Spread = 8.6f;
			r.SizeVariation = 0.35f;
			r.CrownVariation = 0.8f;
			r.StemRadius = 0.36f;
			r.BareStem = 0.42f;
			r.Lean = 4.0f;
			r.Crook = 0.3f;
			r.BarkColour = Color3::FromRGB(112, 86, 70);
			r.BarkAccent = Color3::FromRGB(72, 54, 46);
			r.RootCount = 4.0f;
			r.RootReach = 1.8f;
			r.Forks = 2.0f;
			r.ForkWays = 3.0f;
			r.Flatness = 0.45f;
			r.BranchCount = 54.0f;
			r.BranchAngleLow = 84.0f;
			r.BranchAngleHigh = 40.0f;
			r.LeafLength = 0.78f;
			r.LeafColour = Color3::FromRGB(92, 112, 34);
			r.LeafAccent = Color3::FromRGB(150, 160, 58);
			r.AutumnColour = Color3::FromRGB(158, 104, 48);
			r.Evergreen = 0.9f;
			r.Spacing = 5.4f;
			r.Abundance = 1.0f;
			return r;
		}

		// Roots it let down from its crown stand round it like pillars.
		SpeciesRecipe StranglerFig(SpeciesRecipe r) {
			r.Name = "Strangler Fig";
			r.Height = 20.0f;
			r.Spread = 9.0f;
			r.Stems = 2.0f;
			r.StemRadius = 0.42f;
			r.BareStem = 0.34f;
			r.Lean = 16.0f;
			r.Crook = 0.4f;
			r.BarkColour = Color3::FromRGB(140, 128, 110);
			r.BarkAccent = Color3::FromRGB(98, 86, 72);
			r.Moss = 0.4f;
			r.RootCount = 11.0f;
			r.RootHeight = 0.34f;
			r.RootReach = 3.6f;
			r.RootWeb = 0.05f;
			r.BranchCount = 56.0f;
			r.BranchAngleLow = 84.0f;
			r.BranchAngleHigh = 30.0f;
			r.LeafCount = 6400.0f;
			r.LeafColour = Color3::FromRGB(48, 84, 40);
			r.LeafAccent = Color3::FromRGB(92, 124, 54);
			r.SizeVariation = 0.35f;
			r.Spacing = 8.0f;
			r.Abundance = 0.35f;
			r.CrownVariation = 0.7f;
			return r;
		}

		SpeciesRecipe TreeFern(SpeciesRecipe r) {
			r.Name = "Tree Fern";
			r.Layer = Stratum::Understory;
			r.Height = 3.8f;
			r.StemRadius = 0.1f;
			r.RootFlare = 1.2f;
			r.Lean = 9.0f;
			r.BarkColour = Color3::FromRGB(84, 64, 48);
			r.BarkAccent = Color3::FromRGB(52, 40, 32);
			r.LeafCount = 24.0f;
			r.LeafLength = 2.3f;
			r.LeafWidth = 0.4f;
			r.LeafDroop = 0.5f;
			r.LeafColour = Color3::FromRGB(38, 74, 28);
			r.LeafAccent = Color3::FromRGB(78, 110, 46);
			r.Temperature = {12.0f, 17.0f, 32.0f, 38.0f};
			r.Moisture = {0.6f, 0.7f, 1.0f, 1.0f};
			r.Light = {0.02f, 0.08f, 0.9f, 1.0f};
			r.Spacing = 2.6f;
			r.Abundance = 0.7f;
			r.Shade = 0.4f;
			return r;
		}

		SpeciesRecipe ElephantEar(SpeciesRecipe r) {
			r.Name = "Elephant Ear";
			r.Layer = Stratum::Understory;
			r.Height = 1.0f;
			r.Spread = 1.1f;
			r.SizeVariation = 0.35f;
			r.BladeCount = 13.0f;
			r.BladeWidth = 0.5f;
			r.LeafColour = Color3::FromRGB(46, 88, 34);
			r.LeafAccent = Color3::FromRGB(96, 138, 56);
			r.Evergreen = 1.0f;
			r.Temperature = {16.0f, 20.0f, 34.0f, 40.0f};
			r.Moisture = {0.62f, 0.72f, 1.0f, 1.0f};
			r.Light = {0.02f, 0.08f, 1.0f, 1.0f};
			r.Spacing = 1.2f;
			r.Abundance = 1.4f;
			r.PatchSize = 7.0f;
			r.Shade = 0.6f;
			r.GroundTint = 0.0f;
			r.Flexibility = 0.35f;
			return r;
		}

		// Low broad leaves in the shade between the trunks, where little else grows.
		SpeciesRecipe PrayerPlant(SpeciesRecipe r) {
			r.Name = "Prayer Plant";
			r.Height = 0.5f;
			r.Spread = 0.5f;
			r.SizeVariation = 0.45f;
			r.BladeCount = 16.0f;
			r.BladeWidth = 0.2f;
			r.LeafColour = Color3::FromRGB(38, 76, 32);
			r.LeafAccent = Color3::FromRGB(78, 112, 48);
			r.Light = {0.01f, 0.04f, 0.9f, 1.0f};
			r.Spacing = 0.7f;
			r.Abundance = 3.2f;
			r.PatchSize = 9.0f;
			r.PatchStrength = 0.3f;
			r.Shade = 0.3f;
			return r;
		}

		// Knee-low fronds that stand as close as grass where the light is too weak for grass.
		SpeciesRecipe CarpetFern(SpeciesRecipe r) {
			r.Name = "Carpet Fern";
			r.Layer = Stratum::Ground;
			r.Height = 0.34f;
			r.Spread = 0.36f;
			r.LeafCount = 9.0f;
			r.LeafLength = 0.46f;
			r.LeafWidth = 0.3f;
			r.LeafDroop = 0.4f;
			r.LeafColour = Color3::FromRGB(44, 84, 34);
			r.LeafAccent = Color3::FromRGB(84, 120, 50);
			r.Evergreen = 1.0f;
			r.Temperature = {4.0f, 9.0f, 34.0f, 40.0f};
			r.Moisture = {0.56f, 0.68f, 1.0f, 1.0f};
			r.Light = {0.0f, 0.02f, 0.75f, 1.0f};
			r.Spacing = 0.42f;
			r.Abundance = 2.6f;
			r.PatchSize = 4.0f;
			r.PatchStrength = 0.7f;
			r.Shade = 0.0f;
			return r;
		}

		SpeciesRecipe LeafLitter(SpeciesRecipe r) {
			r.Name = "Leaf Litter";
			r.Form = PlantForm::Litter;
			r.Height = 0.05f;
			r.Spread = 0.45f;
			r.BladeCount = 24.0f;
			r.BladeWidth = 0.15f;
			r.LeafColour = Color3::FromRGB(84, 58, 36);
			r.LeafAccent = Color3::FromRGB(122, 88, 48);
			r.AutumnColour = Color3::FromRGB(96, 62, 34);
			r.Evergreen = 1.0f;
			r.Temperature = {4.0f, 9.0f, 34.0f, 40.0f};
			r.Moisture = {0.4f, 0.56f, 1.0f, 1.0f};
			r.Light = {0.0f, 0.0f, 0.7f, 1.0f};
			r.Spacing = 0.45f;
			r.Abundance = 3.0f;
			r.PatchSize = 6.0f;
			r.PatchStrength = 0.3f;
			r.GroundTint = 0.2f;
			r.Flexibility = 0.0f;
			return r;
		}

		SpeciesRecipe RedGinger(SpeciesRecipe r) {
			r.Name = "Red Ginger";
			r.Height = 1.1f;
			r.Spread = 0.5f;
			r.Stems = 5.0f;
			r.StemRadius = 0.011f;
			r.Lean = 12.0f;
			r.BladeCount = 26.0f;
			r.BladeWidth = 0.075f;
			r.BladeBend = 0.45f;
			r.FlowerCount = 48.0f;
			r.FlowerSpike = 0.3f;
			r.PetalCount = 3.0f;
			r.PetalLength = 0.05f;
			r.PetalWidth = 0.6f;
			r.PetalCup = 46.0f;
			r.PetalColour = Color3::FromRGB(196, 34, 34);
			r.PetalAccent = Color3::FromRGB(224, 72, 48);
			r.LeafColour = Color3::FromRGB(58, 104, 42);
			r.LeafAccent = Color3::FromRGB(112, 146, 66);
			r.Evergreen = 1.0f;
			r.Temperature = {17.0f, 20.0f, 34.0f, 40.0f};
			r.Moisture = {0.6f, 0.7f, 1.0f, 1.0f};
			r.Light = {0.04f, 0.12f, 1.0f, 1.0f};
			r.Fertility = {0.1f, 0.3f, 1.0f, 1.0f};
			r.Abundance = 0.2f;
			r.Spacing = 0.7f;
			r.BloomStart = 0.0f;
			r.BloomEnd = 1.0f;
			return r;
		}

		// Feathery and light green, on a foot like a bell that stands in water.
		SpeciesRecipe SwampCypress(SpeciesRecipe r) {
			r.Name = "Swamp Cypress";
			r.Height = 21.0f;
			r.Spread = 4.2f;
			r.StemRadius = 0.4f;
			r.RootFlare = 1.0f;
			r.BareStem = 0.3f;
			r.BarkColour = Color3::FromRGB(142, 118, 98);
			r.BarkAccent = Color3::FromRGB(98, 80, 66);
			r.RootCount = 9.0f;
			r.RootHeight = 0.15f;
			r.RootReach = 2.1f;
			r.RootWeb = 1.0f;
			r.BranchCount = 80.0f;
			r.BranchAngleLow = 88.0f;
			r.BranchAngleHigh = 40.0f;
			r.BranchDroop = 0.1f;
			r.Whorl = 0.0f;
			r.TwigCount = 7.0f;
			r.TwigDroop = 0.35f;
			r.LeafCount = 4600.0f;
			r.LeafLength = 0.72f;
			r.LeafWidth = 0.52f;
			r.LeafDroop = 0.5f;
			r.LeafColour = Color3::FromRGB(92, 122, 54);
			r.LeafAccent = Color3::FromRGB(142, 162, 84);
			r.AutumnColour = Color3::FromRGB(176, 92, 42);
			r.Evergreen = 0.0f;
			r.Translucency = 0.4f;
			r.Temperature = {5.0f, 10.0f, 28.0f, 34.0f};
			r.Moisture = {0.65f, 0.8f, 1.0f, 1.0f};
			r.WaterDistance = {-1.4f, -1.0f, 0.6f, 2.2f};
			r.Slope = {0.0f, 0.0f, 14.0f, 24.0f};
			r.Spacing = 6.5f;
			r.Abundance = 1.4f;
			r.Sink = 0.3f;
			r.Swell = 0.5f;
			r.SwellHeight = 0.0f;
			return r;
		}

		SpeciesRecipe Mangrove(SpeciesRecipe r) {
			r.Name = "Mangrove";
			r.Leaf = LeafShape::Ovate;
			r.Height = 6.6f;
			r.Spread = 3.1f;
			r.StemRadius = 0.14f;
			r.RootFlare = 0.0f;
			r.BareStem = 0.4f;
			r.Lean = 8.0f;
			r.Crook = 0.4f;
			r.BarkColour = Color3::FromRGB(132, 108, 88);
			r.BarkAccent = Color3::FromRGB(88, 70, 58);
			r.RootCount = 11.0f;
			r.RootHeight = 0.4f;
			r.RootReach = 2.1f;
			r.RootWeb = 0.0f;
			r.BranchCount = 36.0f;
			r.TwigCount = 9.0f;
			r.LeafCount = 3800.0f;
			r.LeafLength = 0.36f;
			r.LeafWidth = 0.52f;
			r.LeafColour = Color3::FromRGB(64, 102, 40);
			r.LeafAccent = Color3::FromRGB(122, 146, 62);
			r.AutumnColour = Color3::FromRGB(170, 150, 60);
			r.Evergreen = 1.0f;
			r.Temperature = {17.0f, 21.0f, 34.0f, 40.0f};
			r.Moisture = {0.6f, 0.74f, 1.0f, 1.0f};
			r.Fertility = {0.0f, 0.0f, 1.0f, 1.0f};
			r.WaterDistance = {-1.4f, -1.0f, 0.4f, 1.1f};
			r.Slope = {0.0f, 0.0f, 14.0f, 24.0f};
			r.Spacing = 4.0f;
			r.Abundance = 2.4f;
			r.PatchStrength = 0.7f;
			r.Shade = 0.7f;
			r.Sink = 0.05f;
			return r;
		}

		SpeciesRecipe ScrewPine(SpeciesRecipe r) {
			r.Name = "Screw Pine";
			r.Height = 5.2f;
			r.Spread = 2.2f;
			r.StemRadius = 0.16f;
			r.RootFlare = 0.0f;
			r.BareStem = 0.42f;
			r.Lean = 9.0f;
			r.Crook = 0.25f;
			r.LightSeeking = 0.4f;
			r.BarkColour = Color3::FromRGB(150, 132, 108);
			r.BarkAccent = Color3::FromRGB(104, 88, 70);
			r.RootCount = 10.0f;
			r.RootHeight = 0.3f;
			r.RootReach = 1.35f;
			r.RootWeb = 0.0f;
			r.Forks = 2.0f;
			r.ForkWays = 3.0f;
			r.LeafCount = 1300.0f;
			r.LeafLength = 1.15f;
			r.LeafWidth = 0.075f;
			r.LeafDroop = 0.55f;
			r.LeafColour = Color3::FromRGB(84, 120, 56);
			r.LeafAccent = Color3::FromRGB(146, 162, 82);
			r.Temperature = {17.0f, 21.0f, 36.0f, 42.0f};
			r.Moisture = {0.4f, 0.55f, 1.0f, 1.0f};
			r.WaterDistance = {0.1f, 0.3f, 6.0f, 14.0f};
			r.Spacing = 4.5f;
			r.Abundance = 0.5f;
			r.Shade = 0.4f;
			return r;
		}

		struct Row {
			// The species it starts from, which comes before it.
			std::string_view From;
			SpeciesRecipe (*Make)(SpeciesRecipe);
		};
		constexpr Row ROWS[] = {
			{"Spruce", WindSpruce},
			{"Hazel", DwarfWillow},
			{"Hazel", DwarfBirch},
			{"Daisy", CottonGrass},
			{"Moss", ReindeerLichen},
			{"Meadow Grass", MarshSedge},
			{"Acacia", SteppeElm},
			{"Gorse", Sagebrush},
			{"Gorse", Broom},
			{"Meadow Grass", SteppeFescue},
			{"Meadow Grass", TussockGrass},
			{"Spruce", Redwood},
			{"Spruce", Hemlock},
			{"Oak", BigleafMaple},
			{"Fern", SwordFern},
			{"Oak", Olive},
			{"Spruce", Juniper},
			{"Pine", StonePine},
			{"Barrel Cactus", GoldenBarrel},
			{"Palm", DragonTree},
			{"Hazel", RockRose},
			{"Lupin", Lavender},
			{"Acacia", UmbrellaThorn},
			{"Dead Tree", Baobab},
			{"Feather Grass", RedOatGrass},
			{"Dragon Tree", JoshuaTree},
			{"Dragon Tree", QuiverTree},
			{"Beech", BottleTree},
			{"Umbrella Thorn", FlameTree},
			{"Hazel", ThornBush},
			{"Oak", Kapok},
			{"Beech", Meranti},
			{"Meranti", StranglerFig},
			{"Meranti", Mahogany},
			{"Palm", TreeFern},
			{"Coltsfoot", ElephantEar},
			{"Elephant Ear", PrayerPlant},
			{"Fern", CarpetFern},
			{"Coltsfoot", LeafLitter},
			{"Lupin", RedGinger},
			{"Spruce", SwampCypress},
			{"Oak", Mangrove},
			{"Dragon Tree", ScrewPine},
		};
	}

	void AddPlanetSpecies(std::vector<SpeciesRecipe> &all) {
		for (const Row &row : ROWS)
			all.push_back(row.Make(*std::ranges::find(all, row.From, &SpeciesRecipe::Name)));
	}
}
