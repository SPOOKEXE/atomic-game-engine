// The species that ship with the engine. Each row starts from the defaults and
// says what makes it itself.

#include "PlanetSpecies.hpp"

#include <algorithm>
#include <vector>

namespace engine::vegetation {

	namespace {
		using core::Color3;

		SpeciesRecipe Oak() {
			SpeciesRecipe r;
			r.Name = "Oak";
			r.Leaf = LeafShape::Lobed;
			r.Height = 13.0f;
			r.Spread = 5.6f;
			r.StemRadius = 0.36f;
			r.RootFlare = 0.8f;
			r.BareStem = 0.24f;
			r.Crook = 0.42f;
			r.BranchCount = 30.0f;
			r.BranchAngleLow = 82.0f;
			r.BranchAngleHigh = 28.0f;
			r.BranchDroop = 0.08f;
			r.LightSeeking = 0.3f;
			r.TwigCount = 11.0f;
			r.LeafCount = 3300.0f;
			r.LeafLength = 0.52f;
			r.LeafWidth = 0.62f;
			r.LeafColour = Color3::FromRGB(70, 104, 40);
			r.LeafAccent = Color3::FromRGB(118, 142, 58);
			r.AutumnColour = Color3::FromRGB(170, 104, 40);
			r.Temperature = {-2.0f, 7.0f, 20.0f, 28.0f};
			r.Moisture = {0.25f, 0.42f, 0.75f, 0.92f};
			r.Fertility = {0.2f, 0.45f, 1.0f, 1.0f};
			r.Spacing = 6.5f;
			r.PatchSize = 55.0f;
			r.Shade = 0.72f;
			r.Sink = 0.2f;
			return r;
		}

		SpeciesRecipe Beech() {
			SpeciesRecipe r = Oak();
			r.Name = "Beech";
			r.Leaf = LeafShape::Ovate;
			r.Height = 16.0f;
			r.Spread = 4.4f;
			r.StemRadius = 0.3f;
			r.RootFlare = 0.5f;
			r.BareStem = 0.34f;
			r.Crook = 0.2f;
			r.BarkColour = Color3::FromRGB(132, 126, 116);
			r.BarkAccent = Color3::FromRGB(98, 94, 86);
			r.BranchCount = 36.0f;
			r.BranchAngleLow = 70.0f;
			r.BranchAngleHigh = 26.0f;
			r.LeafCount = 6000.0f;
			r.LeafLength = 0.42f;
			r.LeafWidth = 0.6f;
			r.LeafColour = Color3::FromRGB(80, 122, 46);
			r.LeafAccent = Color3::FromRGB(136, 164, 70);
			r.AutumnColour = Color3::FromRGB(196, 118, 36);
			r.Temperature = {0.0f, 8.0f, 17.0f, 24.0f};
			r.Moisture = {0.35f, 0.5f, 0.8f, 0.95f};
			r.Shade = 0.82f;
			return r;
		}

		SpeciesRecipe Birch() {
			SpeciesRecipe r;
			r.Name = "Birch";
			r.Height = 12.0f;
			r.Spread = 2.5f;
			r.StemRadius = 0.13f;
			r.RootFlare = 0.35f;
			r.BareStem = 0.36f;
			r.Lean = 6.0f;
			r.Crook = 0.24f;
			r.Crown = CrownShape::Column;
			r.BarkColour = Color3::FromRGB(222, 218, 208);
			r.BarkAccent = Color3::FromRGB(150, 142, 132);
			r.BarkBanding = 0.85f;
			r.BranchCount = 36.0f;
			r.BranchAngleLow = 58.0f;
			r.BranchAngleHigh = 28.0f;
			r.BranchDroop = 0.22f;
			r.LightSeeking = 0.1f;
			r.TwigCount = 10.0f;
			r.TwigDroop = 0.45f;
			r.LeafCount = 4600.0f;
			r.LeafLength = 0.27f;
			r.LeafWidth = 0.7f;
			r.LeafDroop = 0.5f;
			r.LeafColour = Color3::FromRGB(104, 142, 54);
			r.LeafAccent = Color3::FromRGB(156, 178, 82);
			r.AutumnColour = Color3::FromRGB(224, 176, 48);
			r.Temperature = {-12.0f, -2.0f, 13.0f, 21.0f};
			r.Moisture = {0.2f, 0.35f, 0.85f, 1.0f};
			r.Fertility = {0.0f, 0.15f, 0.9f, 1.0f};
			r.Light = {0.35f, 0.6f, 1.0f, 1.0f};
			r.Spacing = 3.6f;
			r.PatchSize = 34.0f;
			r.PatchStrength = 0.65f;
			r.Shade = 0.45f;
			r.Sink = 0.12f;
			r.Flexibility = 0.5f;
			return r;
		}

		SpeciesRecipe Spruce() {
			SpeciesRecipe r;
			r.Name = "Spruce";
			r.Leaf = LeafShape::Needle;
			r.Crown = CrownShape::Cone;
			r.Height = 15.0f;
			r.Spread = 2.7f;
			r.StemRadius = 0.2f;
			r.RootFlare = 0.4f;
			r.BareStem = 0.09f;
			r.Lean = 2.0f;
			r.Crook = 0.05f;
			r.BarkColour = Color3::FromRGB(104, 82, 66);
			r.BarkAccent = Color3::FromRGB(66, 52, 44);
			r.BranchCount = 112.0f;
			r.BranchAngleLow = 98.0f;
			r.BranchAngleHigh = 58.0f;
			r.BranchDroop = 0.2f;
			r.LightSeeking = 0.3f;
			r.Whorl = 7.0f;
			r.TwigCount = 4.0f;
			r.TwigLength = 0.4f;
			r.TwigDroop = 0.16f;
			r.LeafCount = 3300.0f;
			r.LeafLength = 0.6f;
			r.LeafWidth = 0.5f;
			r.LeafDroop = 0.25f;
			r.LeafColour = Color3::FromRGB(38, 68, 44);
			r.LeafAccent = Color3::FromRGB(78, 106, 62);
			r.AutumnColour = Color3::FromRGB(120, 92, 52);
			r.Evergreen = 1.0f;
			r.Translucency = 0.15f;
			r.Temperature = {-25.0f, -10.0f, 10.0f, 17.0f};
			r.Moisture = {0.2f, 0.4f, 0.9f, 1.0f};
			r.Fertility = {0.0f, 0.1f, 1.0f, 1.0f};
			r.Slope = {0.0f, 0.0f, 32.0f, 48.0f};
			r.Spacing = 3.8f;
			r.PatchSize = 60.0f;
			r.Shade = 0.75f;
			r.Sink = 0.18f;
			r.Flexibility = 0.2f;
			return r;
		}

		SpeciesRecipe Pine() {
			SpeciesRecipe r = Spruce();
			r.Name = "Pine";
			r.Crown = CrownShape::Umbrella;
			r.Height = 14.0f;
			r.Spread = 3.0f;
			r.StemRadius = 0.2f;
			r.BareStem = 0.5f;
			r.Lean = 5.0f;
			r.Crook = 0.16f;
			r.BarkColour = Color3::FromRGB(140, 98, 72);
			r.BarkAccent = Color3::FromRGB(92, 64, 50);
			r.BranchCount = 30.0f;
			r.BranchAngleLow = 86.0f;
			r.BranchAngleHigh = 40.0f;
			r.BranchDroop = 0.0f;
			r.LightSeeking = 0.55f;
			r.Whorl = 4.0f;
			r.TwigCount = 7.0f;
			r.TwigLength = 0.42f;
			r.TwigDroop = 0.0f;
			r.LeafCount = 3000.0f;
			r.LeafLength = 0.55f;
			r.LeafWidth = 0.62f;
			r.LeafDroop = 0.0f;
			r.LeafColour = Color3::FromRGB(56, 86, 52);
			r.LeafAccent = Color3::FromRGB(104, 128, 72);
			r.Temperature = {-15.0f, -2.0f, 20.0f, 29.0f};
			r.Moisture = {0.08f, 0.2f, 0.55f, 0.75f};
			r.Light = {0.4f, 0.65f, 1.0f, 1.0f};
			r.Shade = 0.5f;
			r.Spacing = 4.6f;
			return r;
		}

		SpeciesRecipe Willow() {
			SpeciesRecipe r;
			r.Name = "Willow";
			r.Crown = CrownShape::Weeping;
			r.Height = 9.5f;
			r.Spread = 4.6f;
			r.StemRadius = 0.3f;
			r.RootFlare = 0.7f;
			r.BareStem = 0.26f;
			r.Lean = 9.0f;
			r.Crook = 0.4f;
			r.BranchCount = 28.0f;
			r.BranchAngleLow = 64.0f;
			r.BranchAngleHigh = 30.0f;
			r.BranchDroop = 0.42f;
			r.LightSeeking = 0.3f;
			r.TwigCount = 15.0f;
			r.TwigLength = 0.62f;
			r.TwigDroop = 1.0f;
			r.LeafCount = 6200.0f;
			r.LeafLength = 0.44f;
			r.LeafWidth = 0.26f;
			r.LeafDroop = 1.0f;
			r.LeafColour = Color3::FromRGB(112, 138, 62);
			r.LeafAccent = Color3::FromRGB(160, 176, 96);
			r.AutumnColour = Color3::FromRGB(204, 178, 70);
			r.Temperature = {-4.0f, 5.0f, 22.0f, 30.0f};
			r.Moisture = {0.6f, 0.78f, 1.0f, 1.0f};
			r.WaterDistance = {0.1f, 0.3f, 3.0f, 9.0f};
			r.Spacing = 7.0f;
			r.Shade = 0.6f;
			r.Sink = 0.15f;
			r.Flexibility = 0.8f;
			return r;
		}

		SpeciesRecipe Acacia() {
			SpeciesRecipe r;
			r.Name = "Acacia";
			r.Crown = CrownShape::Umbrella;
			r.Height = 7.0f;
			r.Spread = 4.6f;
			r.StemRadius = 0.22f;
			r.BareStem = 0.55f;
			r.Lean = 12.0f;
			r.Crook = 0.45f;
			r.BranchCount = 20.0f;
			r.BranchAngleLow = 58.0f;
			r.BranchAngleHigh = 66.0f;
			r.LightSeeking = 0.15f;
			r.TwigCount = 10.0f;
			r.LeafCount = 4200.0f;
			r.LeafLength = 0.3f;
			r.LeafWidth = 0.5f;
			r.LeafColour = Color3::FromRGB(104, 118, 56);
			r.LeafAccent = Color3::FromRGB(146, 152, 78);
			r.AutumnColour = Color3::FromRGB(150, 126, 66);
			r.Evergreen = 0.7f;
			r.Temperature = {14.0f, 21.0f, 34.0f, 44.0f};
			r.Moisture = {0.08f, 0.16f, 0.4f, 0.55f};
			r.Spacing = 9.0f;
			r.Shade = 0.4f;
			r.Light = {0.6f, 0.8f, 1.0f, 1.0f};
			return r;
		}

		SpeciesRecipe Palm() {
			SpeciesRecipe r;
			r.Name = "Palm";
			r.Form = PlantForm::Palm;
			r.Height = 8.5f;
			r.Spread = 3.4f;
			r.StemRadius = 0.17f;
			r.RootFlare = 0.7f;
			r.Lean = 16.0f;
			r.BarkColour = Color3::FromRGB(142, 122, 98);
			r.BarkAccent = Color3::FromRGB(92, 78, 62);
			r.LeafCount = 24.0f;
			r.LeafLength = 3.5f;
			r.LeafWidth = 0.4f;
			r.LeafDroop = 0.62f;
			r.LeafColour = Color3::FromRGB(78, 118, 46);
			r.LeafAccent = Color3::FromRGB(140, 158, 72);
			r.AutumnColour = Color3::FromRGB(158, 124, 70);
			r.Evergreen = 1.0f;
			r.Temperature = {15.0f, 21.0f, 36.0f, 44.0f};
			r.Moisture = {0.3f, 0.45f, 1.0f, 1.0f};
			r.Spacing = 4.5f;
			r.PatchStrength = 0.6f;
			r.Shade = 0.35f;
			r.Flexibility = 0.55f;
			return r;
		}

		SpeciesRecipe DeadTree() {
			SpeciesRecipe r = Oak();
			r.Name = "Dead Tree";
			r.Leaf = LeafShape::None;
			r.Height = 8.0f;
			r.Spread = 3.0f;
			r.StemRadius = 0.26f;
			r.BareStem = 0.35f;
			r.Crook = 0.6f;
			r.BarkColour = Color3::FromRGB(140, 130, 118);
			r.BarkAccent = Color3::FromRGB(88, 80, 72);
			r.BranchCount = 15.0f;
			r.TwigCount = 3.0f;
			r.LeafCount = 0.0f;
			r.Temperature = {-25.0f, -10.0f, 38.0f, 50.0f};
			r.Moisture = {0.0f, 0.02f, 0.9f, 1.0f};
			r.Fertility = {0.0f, 0.0f, 0.45f, 0.8f};
			r.Abundance = 0.05f;
			r.Shade = 0.1f;
			return r;
		}

		SpeciesRecipe Hazel() {
			SpeciesRecipe r;
			r.Name = "Hazel";
			r.Form = PlantForm::Shrub;
			r.Layer = Stratum::Understory;
			r.Height = 2.3f;
			r.Spread = 0.95f;
			r.Stems = 6.0f;
			r.StemRadius = 0.028f;
			r.RootFlare = 0.0f;
			r.BareStem = 0.12f;
			r.Lean = 34.0f;
			r.Crook = 0.35f;
			r.BranchCount = 42.0f;
			r.BranchAngleLow = 62.0f;
			r.BranchAngleHigh = 38.0f;
			r.TwigCount = 3.0f;
			r.LeafCount = 1100.0f;
			r.LeafLength = 0.17f;
			r.LeafWidth = 0.74f;
			r.LeafColour = Color3::FromRGB(82, 120, 46);
			r.LeafAccent = Color3::FromRGB(128, 154, 66);
			r.AutumnColour = Color3::FromRGB(200, 160, 56);
			r.Temperature = {-8.0f, 4.0f, 20.0f, 28.0f};
			r.Moisture = {0.25f, 0.4f, 0.85f, 1.0f};
			r.Light = {0.08f, 0.25f, 0.85f, 1.0f};
			r.Spacing = 2.2f;
			r.PatchSize = 14.0f;
			r.PatchStrength = 0.75f;
			r.Abundance = 0.55f;
			r.Shade = 0.4f;
			r.Collision = 0.0f;
			r.Flexibility = 0.5f;
			return r;
		}

		SpeciesRecipe Gorse() {
			SpeciesRecipe r = Hazel();
			r.Name = "Gorse";
			r.Leaf = LeafShape::Needle;
			r.Height = 1.2f;
			r.Spread = 0.7f;
			r.Stems = 9.0f;
			r.Lean = 48.0f;
			r.BranchCount = 54.0f;
			r.LeafCount = 1000.0f;
			r.LeafLength = 0.16f;
			r.LeafWidth = 0.32f;
			r.LeafColour = Color3::FromRGB(70, 96, 46);
			r.LeafAccent = Color3::FromRGB(210, 172, 40);
			r.Evergreen = 1.0f;
			r.Temperature = {-2.0f, 6.0f, 24.0f, 32.0f};
			r.Moisture = {0.08f, 0.2f, 0.5f, 0.68f};
			r.Fertility = {0.0f, 0.0f, 0.5f, 0.8f};
			r.Light = {0.5f, 0.75f, 1.0f, 1.0f};
			r.Slope = {0.0f, 0.0f, 35.0f, 50.0f};
			r.Abundance = 0.35f;
			return r;
		}

		SpeciesRecipe BroadFern() {
			SpeciesRecipe r;
			r.Name = "Fern";
			r.Form = PlantForm::Fern;
			r.Layer = Stratum::Understory;
			r.Height = 0.6f;
			r.Spread = 0.6f;
			r.LeafCount = 12.0f;
			r.LeafLength = 0.85f;
			r.LeafWidth = 0.34f;
			r.LeafDroop = 0.6f;
			r.LeafColour = Color3::FromRGB(66, 108, 42);
			r.LeafAccent = Color3::FromRGB(128, 160, 70);
			r.AutumnColour = Color3::FromRGB(162, 104, 48);
			r.Evergreen = 0.25f;
			r.Temperature = {-4.0f, 5.0f, 24.0f, 32.0f};
			r.Moisture = {0.42f, 0.58f, 1.0f, 1.0f};
			r.Fertility = {0.1f, 0.3f, 1.0f, 1.0f};
			r.Light = {0.05f, 0.12f, 0.6f, 0.88f};
			r.Slope = {0.0f, 0.0f, 38.0f, 55.0f};
			r.Spacing = 0.75f;
			r.PatchSize = 9.0f;
			r.PatchStrength = 0.8f;
			r.Abundance = 2.0f;
			r.Shade = 0.35f;
			r.SlopeAlign = 0.5f;
			r.Collision = 0.0f;
			r.Flexibility = 0.7f;
			return r;
		}

		SpeciesRecipe Log() {
			SpeciesRecipe r;
			r.Name = "Fallen Log";
			r.Form = PlantForm::Log;
			r.Layer = Stratum::Understory;
			r.Height = 3.6f;
			r.Spread = 0.45f;
			r.StemRadius = 0.22f;
			r.Crook = 0.4f;
			r.BranchCount = 4.0f;
			r.BarkColour = Color3::FromRGB(104, 86, 68);
			r.BarkAccent = Color3::FromRGB(62, 52, 44);
			r.LeafColour = Color3::FromRGB(92, 112, 44);
			r.LeafAccent = Color3::FromRGB(92, 112, 44);
			r.CentreColour = Color3::FromRGB(176, 140, 98);
			r.Temperature = {-20.0f, -5.0f, 26.0f, 36.0f};
			r.Moisture = {0.25f, 0.45f, 1.0f, 1.0f};
			r.Light = {0.0f, 0.0f, 0.55f, 0.75f};
			r.Slope = {0.0f, 0.0f, 12.0f, 22.0f};
			r.Abundance = 0.07f;
			r.Spacing = 3.5f;
			r.Shade = 0.0f;
			r.SlopeAlign = 1.0f;
			r.Sink = 0.0f;
			r.Flexibility = 0.0f;
			r.Evergreen = 1.0f;
			return r;
		}

		SpeciesRecipe Saguaro() {
			SpeciesRecipe r;
			r.Name = "Saguaro";
			r.Form = PlantForm::Cactus;
			r.Height = 4.6f;
			r.Spread = 0.85f;
			r.StemRadius = 0.24f;
			r.Lean = 4.0f;
			r.BranchCount = 3.0f;
			r.Ribs = 14.0f;
			r.BarkColour = Color3::FromRGB(96, 122, 76);
			r.BarkAccent = Color3::FromRGB(64, 86, 56);
			r.FlowerCount = 4.0f;
			r.PetalLength = 0.06f;
			r.Temperature = {12.0f, 20.0f, 42.0f, 52.0f};
			r.Moisture = {0.0f, 0.0f, 0.18f, 0.28f};
			r.Fertility = {0.0f, 0.0f, 1.0f, 1.0f};
			r.Spacing = 6.0f;
			r.Abundance = 0.8f;
			r.Shade = 0.05f;
			r.Flexibility = 0.03f;
			r.Evergreen = 1.0f;
			return r;
		}

		SpeciesRecipe BarrelCactus() {
			SpeciesRecipe r = Saguaro();
			r.Name = "Barrel Cactus";
			r.Layer = Stratum::Understory;
			r.Height = 0.42f;
			r.Spread = 0.25f;
			r.StemRadius = 0.21f;
			r.BranchCount = 0.0f;
			r.Ribs = 18.0f;
			r.FlowerCount = 5.0f;
			r.PetalLength = 0.035f;
			r.PetalColour = Color3::FromRGB(224, 92, 122);
			r.PetalAccent = Color3::FromRGB(236, 150, 70);
			r.Spacing = 1.6f;
			r.PatchSize = 12.0f;
			r.PatchStrength = 0.7f;
			r.Abundance = 0.6f;
			return r;
		}

		SpeciesRecipe MeadowGrass() {
			SpeciesRecipe r;
			r.Name = "Meadow Grass";
			r.Form = PlantForm::Grass;
			r.Layer = Stratum::Ground;
			r.Height = 0.42f;
			r.Spread = 0.42f;
			r.SizeVariation = 0.45f;
			r.BladeCount = 52.0f;
			r.BladeWidth = 0.0105f;
			r.BladeBend = 0.7f;
			r.LeafColour = Color3::FromRGB(73, 86, 44);
			r.LeafAccent = Color3::FromRGB(89, 98, 52);
			r.AutumnColour = Color3::FromRGB(182, 164, 96);
			r.Evergreen = 0.6f;
			r.Temperature = {-8.0f, 3.0f, 26.0f, 36.0f};
			r.Moisture = {0.12f, 0.28f, 0.8f, 0.95f};
			r.Fertility = {0.0f, 0.15f, 1.0f, 1.0f};
			r.Slope = {0.0f, 0.0f, 38.0f, 55.0f};
			r.Light = {0.2f, 0.5f, 1.0f, 1.0f};
			r.Abundance = 6.0f;
			r.Spacing = 0.12f;
			r.PatchSize = 2.8f;
			r.PatchStrength = 0.8f;
			r.Shade = 0.0f;
			r.SlopeAlign = 0.35f;
			r.Sink = 0.03f;
			r.GroundTint = 0.6f;
			r.Collision = 0.0f;
			r.Flexibility = 1.0f;
			return r;
		}

		SpeciesRecipe ShortGrass() {
			SpeciesRecipe r = MeadowGrass();
			r.Name = "Short Grass";
			r.Height = 0.22f;
			r.SizeVariation = 0.28f;
			r.Spread = 0.46f;
			r.BladeCount = 56.0f;
			r.BladeWidth = 0.0125f;
			r.BladeBend = 0.95f;
			r.LeafColour = Color3::FromRGB(66, 83, 40);
			r.LeafAccent = Color3::FromRGB(82, 95, 49);
			r.Temperature = {-12.0f, -2.0f, 24.0f, 34.0f};
			r.Moisture = {0.2f, 0.35f, 0.85f, 1.0f};
			r.Light = {0.0f, 0.14f, 1.0f, 1.0f};
			r.Abundance = 5.0f;
			r.PatchSize = 1.9f;
			r.PatchStrength = 0.3f;
			return r;
		}

		// Round leaves in groups close to the ground, which fill in between the grasses.
		SpeciesRecipe Coltsfoot() {
			SpeciesRecipe r = MeadowGrass();
			r.Name = "Coltsfoot";
			r.Leaf = LeafShape::Lobed;
			r.Height = 0.17f;
			r.Spread = 0.44f;
			r.SizeVariation = 0.4f;
			r.BladeCount = 13.0f;
			r.BladeWidth = 0.1f;
			r.LeafColour = Color3::FromRGB(59, 78, 38);
			r.LeafAccent = Color3::FromRGB(77, 93, 49);
			r.Light = {0.0f, 0.2f, 1.0f, 1.0f};
			r.Abundance = 4.5f;
			r.Spacing = 0.12f;
			r.PatchSize = 2.4f;
			r.PatchStrength = 1.0f;
			r.GroundTint = 0.35f;
			r.Flexibility = 0.4f;
			return r;
		}

		SpeciesRecipe TallGrass() {
			SpeciesRecipe r = MeadowGrass();
			r.Name = "Feather Grass";
			r.Height = 0.72f;
			r.Spread = 0.36f;
			r.BladeCount = 26.0f;
			r.BladeWidth = 0.009f;
			r.BladeBend = 0.45f;
			r.SeedHead = 0.22f;
			r.LeafColour = Color3::FromRGB(134, 142, 66);
			r.LeafAccent = Color3::FromRGB(198, 184, 116);
			r.PetalColour = Color3::FromRGB(178, 156, 104);
			r.PetalAccent = Color3::FromRGB(204, 186, 138);
			r.Temperature = {2.0f, 11.0f, 32.0f, 42.0f};
			r.Moisture = {0.08f, 0.18f, 0.5f, 0.68f};
			r.Light = {0.5f, 0.75f, 1.0f, 1.0f};
			r.Abundance = 1.7f;
			r.PatchSize = 11.0f;
			r.PatchStrength = 0.85f;
			r.GroundTint = 0.45f;
			return r;
		}

		SpeciesRecipe Sedge() {
			SpeciesRecipe r = MeadowGrass();
			r.Name = "Sedge";
			r.Height = 0.34f;
			r.Spread = 0.34f;
			r.BladeCount = 34.0f;
			r.BladeWidth = 0.009f;
			r.BladeBend = 0.8f;
			r.LeafColour = Color3::FromRGB(122, 128, 62);
			r.LeafAccent = Color3::FromRGB(178, 158, 86);
			r.Temperature = {-22.0f, -12.0f, 7.0f, 14.0f};
			r.Moisture = {0.2f, 0.4f, 1.0f, 1.0f};
			r.Abundance = 4.0f;
			r.PatchStrength = 0.6f;
			r.GroundTint = 0.4f;
			return r;
		}

		SpeciesRecipe Reed() {
			SpeciesRecipe r = MeadowGrass();
			r.Name = "Bulrush";
			r.Height = 1.9f;
			r.Spread = 0.4f;
			r.BladeCount = 13.0f;
			r.BladeWidth = 0.03f;
			r.BladeBend = 0.16f;
			r.SeedHead = 0.11f;
			r.LeafColour = Color3::FromRGB(98, 126, 58);
			r.LeafAccent = Color3::FromRGB(158, 162, 92);
			r.PetalColour = Color3::FromRGB(92, 58, 36);
			r.PetalAccent = Color3::FromRGB(110, 72, 44);
			r.Temperature = {-6.0f, 3.0f, 32.0f, 40.0f};
			r.Moisture = {0.72f, 0.86f, 1.0f, 1.0f};
			r.WaterDistance = {-0.8f, -0.5f, 0.35f, 0.9f};
			r.Light = {0.35f, 0.6f, 1.0f, 1.0f};
			r.Abundance = 9.0f;
			r.Spacing = 0.35f;
			r.PatchSize = 8.0f;
			r.PatchStrength = 0.6f;
			r.GroundTint = 0.15f;
			r.Flexibility = 0.6f;
			return r;
		}

		SpeciesRecipe Agave() {
			SpeciesRecipe r = MeadowGrass();
			r.Name = "Agave";
			r.Layer = Stratum::Understory;
			r.Height = 0.75f;
			r.Spread = 0.2f;
			r.BladeCount = 22.0f;
			r.BladeWidth = 0.11f;
			r.BladeBend = 0.75f;
			r.LeafColour = Color3::FromRGB(110, 138, 112);
			r.LeafAccent = Color3::FromRGB(154, 170, 134);
			r.Evergreen = 1.0f;
			r.Temperature = {10.0f, 18.0f, 40.0f, 50.0f};
			r.Moisture = {0.0f, 0.03f, 0.24f, 0.36f};
			r.Abundance = 0.5f;
			r.Spacing = 1.8f;
			r.GroundTint = 0.0f;
			r.Flexibility = 0.05f;
			return r;
		}

		SpeciesRecipe Daisy() {
			SpeciesRecipe r;
			r.Name = "Daisy";
			r.Form = PlantForm::Flower;
			r.Layer = Stratum::Ground;
			r.Height = 0.34f;
			r.Spread = 0.16f;
			r.Stems = 4.0f;
			r.StemRadius = 0.0022f;
			r.Lean = 18.0f;
			r.BladeCount = 7.0f;
			r.BladeWidth = 0.024f;
			r.BladeBend = 0.7f;
			r.FlowerCount = 4.0f;
			r.PetalCount = 13.0f;
			r.PetalLength = 0.03f;
			r.PetalWidth = 0.42f;
			r.PetalCup = 8.0f;
			r.PetalColour = Color3::FromRGB(246, 244, 238);
			r.PetalAccent = Color3::FromRGB(238, 226, 232);
			r.CentreColour = Color3::FromRGB(238, 184, 40);
			r.CentreSize = 0.42f;
			r.BloomStart = 0.05f;
			r.BloomEnd = 0.55f;
			r.LeafColour = Color3::FromRGB(84, 122, 46);
			r.LeafAccent = Color3::FromRGB(128, 156, 66);
			r.Evergreen = 0.4f;
			r.Temperature = {0.0f, 7.0f, 20.0f, 27.0f};
			r.Moisture = {0.25f, 0.4f, 0.7f, 0.85f};
			r.Fertility = {0.15f, 0.35f, 1.0f, 1.0f};
			r.Light = {0.45f, 0.7f, 1.0f, 1.0f};
			r.Slope = {0.0f, 0.0f, 32.0f, 45.0f};
			r.Abundance = 0.75f;
			r.Spacing = 0.18f;
			r.PatchSize = 6.0f;
			r.PatchStrength = 0.95f;
			r.Shade = 0.0f;
			r.Sink = 0.01f;
			r.GroundTint = 0.3f;
			r.Collision = 0.0f;
			r.Flexibility = 0.9f;
			return r;
		}

		SpeciesRecipe Poppy() {
			SpeciesRecipe r = Daisy();
			r.Name = "Poppy";
			r.Height = 0.5f;
			r.Stems = 3.0f;
			r.FlowerCount = 3.0f;
			r.PetalCount = 5.0f;
			r.PetalLength = 0.05f;
			r.PetalWidth = 1.05f;
			r.PetalCup = 38.0f;
			r.PetalColour = Color3::FromRGB(206, 36, 26);
			r.PetalAccent = Color3::FromRGB(228, 76, 40);
			r.CentreColour = Color3::FromRGB(36, 30, 34);
			r.CentreSize = 0.22f;
			r.Temperature = {4.0f, 12.0f, 26.0f, 33.0f};
			r.Moisture = {0.12f, 0.22f, 0.5f, 0.66f};
			r.PatchSize = 9.0f;
			return r;
		}

		SpeciesRecipe Cornflower() {
			SpeciesRecipe r = Daisy();
			r.Name = "Cornflower";
			r.Height = 0.46f;
			r.Stems = 3.0f;
			r.FlowerCount = 3.0f;
			r.PetalCount = 9.0f;
			r.PetalLength = 0.028f;
			r.PetalWidth = 0.6f;
			r.PetalCup = 34.0f;
			r.PetalColour = Color3::FromRGB(66, 92, 206);
			r.PetalAccent = Color3::FromRGB(108, 100, 216);
			r.CentreColour = Color3::FromRGB(86, 48, 140);
			r.CentreSize = 0.35f;
			r.Temperature = {2.0f, 9.0f, 23.0f, 30.0f};
			r.Moisture = {0.18f, 0.3f, 0.6f, 0.75f};
			return r;
		}

		SpeciesRecipe Buttercup() {
			SpeciesRecipe r = Daisy();
			r.Name = "Buttercup";
			r.Height = 0.38f;
			r.Stems = 3.0f;
			r.FlowerCount = 7.0f;
			r.PetalCount = 5.0f;
			r.PetalLength = 0.019f;
			r.PetalWidth = 1.0f;
			r.PetalCup = 34.0f;
			r.PetalColour = Color3::FromRGB(248, 206, 26);
			r.PetalAccent = Color3::FromRGB(250, 220, 70);
			r.CentreColour = Color3::FromRGB(206, 184, 40);
			r.Temperature = {-3.0f, 5.0f, 18.0f, 25.0f};
			r.Moisture = {0.4f, 0.55f, 0.9f, 1.0f};
			return r;
		}

		SpeciesRecipe Lupin() {
			SpeciesRecipe r = Daisy();
			r.Name = "Lupin";
			r.Height = 0.75f;
			r.Spread = 0.26f;
			r.Stems = 3.0f;
			r.StemRadius = 0.004f;
			r.Lean = 10.0f;
			r.BladeCount = 10.0f;
			r.BladeWidth = 0.034f;
			r.FlowerCount = 60.0f;
			r.FlowerSpike = 0.46f;
			r.PetalCount = 3.0f;
			r.PetalLength = 0.03f;
			r.PetalWidth = 0.75f;
			r.PetalCup = 30.0f;
			r.PetalColour = Color3::FromRGB(104, 70, 184);
			r.PetalAccent = Color3::FromRGB(196, 96, 172);
			r.CentreSize = 0.0f;
			r.Temperature = {-8.0f, 0.0f, 15.0f, 22.0f};
			r.Moisture = {0.3f, 0.45f, 0.8f, 0.95f};
			r.PatchSize = 8.0f;
			r.Abundance = 0.45f;
			r.Spacing = 0.3f;
			r.BloomStart = 0.12f;
			return r;
		}

		SpeciesRecipe Heather() {
			SpeciesRecipe r = Lupin();
			r.Name = "Heather";
			r.Height = 0.32f;
			r.Spread = 0.3f;
			r.Stems = 9.0f;
			r.StemRadius = 0.002f;
			r.Lean = 34.0f;
			r.BladeCount = 8.0f;
			r.BladeWidth = 0.014f;
			r.FlowerCount = 63.0f;
			r.FlowerSpike = 0.6f;
			r.PetalLength = 0.016f;
			r.PetalColour = Color3::FromRGB(164, 92, 148);
			r.PetalAccent = Color3::FromRGB(196, 132, 178);
			r.LeafColour = Color3::FromRGB(92, 98, 58);
			r.LeafAccent = Color3::FromRGB(130, 120, 74);
			r.Temperature = {-14.0f, -4.0f, 11.0f, 18.0f};
			r.Moisture = {0.35f, 0.5f, 0.95f, 1.0f};
			r.Fertility = {0.0f, 0.0f, 0.4f, 0.62f};
			r.Abundance = 2.6f;
			r.Spacing = 0.25f;
			r.PatchSize = 10.0f;
			r.PatchStrength = 0.85f;
			r.BloomStart = 0.2f;
			r.BloomEnd = 0.7f;
			return r;
		}

		SpeciesRecipe Moss() {
			SpeciesRecipe r;
			r.Name = "Moss";
			r.Form = PlantForm::Moss;
			r.Layer = Stratum::Ground;
			r.Height = 0.055f;
			r.Spread = 0.3f;
			r.LeafColour = Color3::FromRGB(86, 112, 34);
			r.LeafAccent = Color3::FromRGB(138, 152, 54);
			r.AutumnColour = Color3::FromRGB(116, 112, 52);
			r.Evergreen = 1.0f;
			r.Translucency = 0.1f;
			r.Temperature = {-18.0f, -6.0f, 13.0f, 22.0f};
			r.Moisture = {0.5f, 0.68f, 1.0f, 1.0f};
			r.Fertility = {0.0f, 0.0f, 1.0f, 1.0f};
			r.Light = {0.0f, 0.0f, 0.75f, 1.0f};
			r.Slope = {0.0f, 0.0f, 50.0f, 70.0f};
			r.Abundance = 3.0f;
			r.Spacing = 0.25f;
			r.PatchSize = 5.0f;
			r.PatchStrength = 0.8f;
			r.Shade = 0.0f;
			r.SlopeAlign = 1.0f;
			r.Sink = 0.0f;
			r.GroundTint = 0.5f;
			r.Collision = 0.0f;
			r.Flexibility = 0.0f;
			return r;
		}

		SpeciesRecipe FlyAgaric() {
			SpeciesRecipe r;
			r.Name = "Fly Agaric";
			r.Form = PlantForm::Mushroom;
			r.Layer = Stratum::Ground;
			r.Height = 0.15f;
			r.Spread = 0.075f;
			r.Stems = 3.0f;
			r.StemRadius = 0.015f;
			r.RootFlare = 0.5f;
			r.Lean = 14.0f;
			r.BarkColour = Color3::FromRGB(232, 222, 202);
			r.BarkAccent = Color3::FromRGB(196, 180, 154);
			r.PetalColour = Color3::FromRGB(190, 38, 24);
			r.PetalAccent = Color3::FromRGB(216, 84, 40);
			r.CentreColour = Color3::FromRGB(228, 214, 188);
			r.CapHeight = 0.62f;
			r.Evergreen = 1.0f;
			r.BloomStart = 0.0f;
			r.BloomEnd = 1.0f;
			r.Temperature = {-4.0f, 3.0f, 16.0f, 22.0f};
			r.Moisture = {0.5f, 0.62f, 1.0f, 1.0f};
			r.Light = {0.0f, 0.0f, 0.55f, 0.8f};
			r.Abundance = 0.09f;
			r.Spacing = 1.0f;
			r.PatchSize = 6.0f;
			r.PatchStrength = 0.9f;
			r.Shade = 0.0f;
			r.SlopeAlign = 0.1f;
			r.Sink = 0.0f;
			r.Collision = 0.0f;
			r.Flexibility = 0.02f;
			return r;
		}

		std::vector<SpeciesRecipe> Library() {
			std::vector<SpeciesRecipe> all{
				Oak(),		  Beech(),	   Birch(),		   Spruce(),	  Pine(),		Willow(),
				Acacia(),	  Palm(),	   DeadTree(),	   Hazel(),		  Gorse(),		BroadFern(),
				Log(),		  Saguaro(),   BarrelCactus(), MeadowGrass(), ShortGrass(), TallGrass(),
				Coltsfoot(),  Sedge(),	   Reed(),		   Agave(),		  Daisy(),		Poppy(),
				Cornflower(), Buttercup(), Lupin(),		   Heather(),	  Moss(),		FlyAgaric(),
			};
			AddPlanetSpecies(all);
			for (SpeciesRecipe &recipe : all)
				ClampSpecies(recipe);
			std::ranges::sort(all, {}, &SpeciesRecipe::Name);
			return all;
		}
	}

	std::span<const SpeciesRecipe> BuiltInSpecies() {
		static const std::vector<SpeciesRecipe> LIBRARY = Library();
		return LIBRARY;
	}

	const SpeciesRecipe *FindBuiltInSpecies(std::string_view name) {
		const std::span<const SpeciesRecipe> all = BuiltInSpecies();
		const auto found = std::ranges::lower_bound(all, name, {}, [](const SpeciesRecipe &recipe) {
			return std::string_view(recipe.Name);
		});
		return found == all.end() || found->Name != name ? nullptr : &*found;
	}
}
