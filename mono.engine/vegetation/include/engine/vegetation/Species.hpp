#pragma once

// What a plant species is: numbers, not a mesh.
//
// A `SpeciesRecipe` says how tall, how branched and how leafy a species is, what
// it looks like through the year, and which climate it likes. `Growth.hpp` turns
// one into plants, `Placement.hpp` decides where it grows.
//
// Every number is a row of `SpeciesFields`: its group, name, range and what it
// does. The JSON reader and writer, the validator, the script surface and
// Studio's editor all walk that one table, so a parameter added there exists
// everywhere.
//
// JSON colours are `#rrggbb` as a person picks them. In memory they are linear.
//
// @tier L8 · shared

#include <engine/core/types/Color3.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace engine::vegetation {

	// Which generator grows the species.
	enum class PlantForm : uint8_t {
		// A stem that carries branches: broadleaf, conifer, birch, willow, dead trees.
		Tree,
		// A bare stem with a crown of fronds.
		Palm,
		// Several branched stems from one root.
		Shrub,
		// Fronds from the ground.
		Fern,
		// Curved blades from one root: grass, reeds, agave.
		Grass,
		// Stems with petalled heads.
		Flower,
		// A low cushion on the ground.
		Moss,
		// Ribbed columns with arms.
		Cactus,
		// Capped stems.
		Mushroom,
		// A fallen stem.
		Log,
		// Dead leaves that lie on the ground, curled and of several shapes.
		Litter,
	};
	inline constexpr size_t PLANT_FORM_COUNT = 11;

	// Which plants compete with each other for ground. Taller strata are placed
	// first and shade the ones below.
	enum class Stratum : uint8_t { Canopy, Understory, Ground };
	inline constexpr size_t STRATUM_COUNT = 3;

	// The outline first-order branches fill.
	enum class CrownShape : uint8_t { Round, Cone, Umbrella, Column, Weeping };
	inline constexpr size_t CROWN_SHAPE_COUNT = 5;

	// What one leaf is built as.
	enum class LeafShape : uint8_t {
		None,
		// A blade folded along its midrib.
		Ovate,
		// A wide blade with shoulders, for oak and maple.
		Lobed,
		// A spray of needles.
		Needle,
	};
	inline constexpr size_t LEAF_SHAPE_COUNT = 4;

	std::string_view Describe(PlantForm form);
	std::string_view Describe(Stratum stratum);
	std::string_view Describe(CrownShape shape);
	std::string_view Describe(LeafShape shape);
	std::optional<PlantForm> PlantFormNamed(std::string_view name);
	std::optional<Stratum> StratumNamed(std::string_view name);
	std::optional<CrownShape> CrownShapeNamed(std::string_view name);
	std::optional<LeafShape> LeafShapeNamed(std::string_view name);

	// A tolerance curve: nothing below `Minimum` or above `Maximum`, all of it
	// between `Low` and `High`, and a smooth rise between.
	struct NicheBand {
		float Minimum = 0.0f;
		float Low = 0.0f;
		float High = 1.0f;
		float Maximum = 1.0f;

		bool operator==(const NicheBand &) const = default;
	};

	// How well `value` suits a band, from 0 to 1.
	float Suitability(const NicheBand &band, float value);

	// The longest species name, in bytes.
	inline constexpr size_t MAXIMUM_SPECIES_NAME = 64;
	// The longest recipe text the reader looks at.
	inline constexpr size_t MAXIMUM_RECIPE_BYTES = 64 * 1024;

	// One species. Lengths are metres, angles degrees, and a share is 0 to 1.
	// `SpeciesFields` documents each number and holds its range.
	struct SpeciesRecipe {
		std::string Name = "Plant";
		PlantForm Form = PlantForm::Tree;
		Stratum Layer = Stratum::Canopy;
		CrownShape Crown = CrownShape::Round;
		LeafShape Leaf = LeafShape::Ovate;

		// Size
		float Height = 8.0f;
		float Spread = 3.0f;
		float SizeVariation = 0.25f;
		float CrownVariation = 0.0f;
		float Stems = 1.0f;

		// Stem
		float StemRadius = 0.18f;
		float RootFlare = 0.5f;
		float BareStem = 0.3f;
		float Lean = 4.0f;
		float Crook = 0.25f;
		core::Color3 BarkColour = core::Color3::FromRGB(96, 78, 62);
		core::Color3 BarkAccent = core::Color3::FromRGB(66, 54, 44);
		float BarkBanding = 0.0f;
		float Moss = 0.0f;
		float Swell = 0.0f;
		float SwellHeight = 0.35f;
		float Forks = 0.0f;
		float ForkWays = 2.0f;
		float WindLean = 0.0f;

		// Roots
		float RootCount = 0.0f;
		float RootHeight = 0.12f;
		float RootReach = 1.5f;
		float RootWeb = 1.0f;

		// Branches
		float BranchCount = 28.0f;
		float BranchAngleLow = 75.0f;
		float BranchAngleHigh = 35.0f;
		float BranchDroop = 0.1f;
		float LightSeeking = 0.25f;
		float Whorl = 0.0f;
		float TwigCount = 7.0f;
		float TwigLength = 0.45f;
		float TwigDroop = 0.1f;
		float Flatness = 0.0f;

		// Leaves
		float LeafCount = 2200.0f;
		float LeafLength = 0.24f;
		float LeafWidth = 0.55f;
		float LeafDroop = 0.25f;
		float Tufted = 0.0f;
		core::Color3 LeafColour = core::Color3::FromRGB(84, 122, 44);
		core::Color3 LeafAccent = core::Color3::FromRGB(122, 150, 62);
		core::Color3 AutumnColour = core::Color3::FromRGB(186, 112, 38);
		float Evergreen = 0.0f;
		float Translucency = 0.5f;

		// Blades
		float BladeCount = 8.0f;
		float BladeWidth = 0.02f;
		float BladeBend = 0.5f;
		float SeedHead = 0.0f;

		// Flowers
		float FlowerCount = 0.0f;
		float FlowerSpike = 0.0f;
		float PetalCount = 6.0f;
		float PetalLength = 0.03f;
		float PetalWidth = 0.5f;
		float PetalCup = 25.0f;
		core::Color3 PetalColour = core::Color3::FromRGB(240, 240, 240);
		core::Color3 PetalAccent = core::Color3::FromRGB(230, 220, 235);
		core::Color3 CentreColour = core::Color3::FromRGB(236, 190, 52);
		float CentreSize = 0.35f;
		float BloomStart = 0.0f;
		float BloomEnd = 0.5f;

		// Body: cactus ribs and mushroom caps
		float Ribs = 12.0f;
		float CapHeight = 0.5f;

		// Niche
		NicheBand Temperature{-5.0f, 5.0f, 22.0f, 32.0f};
		NicheBand Moisture{0.15f, 0.35f, 0.8f, 1.0f};
		NicheBand Fertility{0.0f, 0.25f, 1.0f, 1.0f};
		NicheBand Slope{0.0f, 0.0f, 25.0f, 40.0f};
		NicheBand Light{0.0f, 0.4f, 1.0f, 1.0f};
		NicheBand WaterDistance{0.2f, 1.0f, 10000.0f, 10000.0f};

		// Placement
		float Abundance = 1.0f;
		float Spacing = 2.0f;
		float PatchSize = 30.0f;
		float PatchStrength = 0.4f;
		float Shade = 0.6f;
		float SlopeAlign = 0.0f;
		float Sink = 0.05f;
		float GroundTint = 0.0f;
		float Collision = 1.0f;

		// Wind
		float Flexibility = 0.3f;

		bool operator==(const SpeciesRecipe &) const = default;
	};

	// What a `SpeciesField` holds.
	enum class SpeciesFieldKind : uint8_t {
		// One float.
		Number,
		// One float that is always whole.
		Count,
		// Three floats: linear red, green, blue.
		Colour,
		// Four floats: a `NicheBand`.
		Band,
	};

	// One parameter of a recipe.
	struct SpeciesField {
		// The JSON object it sits in, and the heading an editor puts it under.
		std::string_view Group;
		std::string_view Name;
		SpeciesFieldKind Kind = SpeciesFieldKind::Number;
		// The range of each float. Colours use 0 to 1.
		float Minimum = 0.0f;
		float Maximum = 1.0f;
		std::string_view Description;
		// The first float of the field in a recipe.
		float *(*Slot)(SpeciesRecipe &recipe) = nullptr;

		// How many floats `Slot` points at.
		size_t Width() const {
			return Kind == SpeciesFieldKind::Colour ? 3 : Kind == SpeciesFieldKind::Band ? 4 : 1;
		}
		const float *Read(const SpeciesRecipe &recipe) const {
			return Slot(const_cast<SpeciesRecipe &>(recipe));
		}
	};

	// Every numeric parameter, in file order. Grouped: rows of one group are
	// next to each other.
	std::span<const SpeciesField> SpeciesFields();

	// The field `name` in any group, or null.
	const SpeciesField *FindSpeciesField(std::string_view name);

	// Brings every number into its range and makes counts whole. A number that is
	// not finite takes the default. Bands are put in rising order.
	void ClampSpecies(SpeciesRecipe &recipe);

	// Whether `name` can name a species: 1 to `MAXIMUM_SPECIES_NAME` bytes of
	// letters, digits, spaces, underscores, hyphens and dots, starting with a letter.
	bool IsSpeciesName(std::string_view name);

	// A content hash of everything in the recipe. Equal recipes hash equally in
	// any process.
	uint64_t SpeciesSignature(const SpeciesRecipe &recipe);

	// The recipe as indented JSON. Every field is written, so a saved file keeps
	// its meaning when a default changes.
	std::string WriteSpecies(const SpeciesRecipe &recipe);

	// Reads JSON text into `out`. A field the text leaves out keeps the value
	// `out` had, so a caller can start from a built-in species.
	//
	// The text is untrusted: it is bounded, and a wrong type, an unknown field
	// or a bad name refuses the whole recipe with a reason. Numbers outside
	// their range are clamped.
	//
	// @return Empty on success, otherwise why it was refused; `out` is unchanged.
	std::string ReadSpecies(std::string_view text, SpeciesRecipe &out);

	// The species that ship with the engine, sorted by name.
	std::span<const SpeciesRecipe> BuiltInSpecies();

	// The built-in species of that name, or null.
	const SpeciesRecipe *FindBuiltInSpecies(std::string_view name);
}
