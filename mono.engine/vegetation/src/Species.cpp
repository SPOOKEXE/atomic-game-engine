#include "Seeds.hpp"

#include <engine/vegetation/Species.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>

namespace engine::vegetation {

	namespace {
		constexpr std::array<std::string_view, PLANT_FORM_COUNT> FORM_NAMES{
			"Tree", "Palm", "Shrub", "Fern", "Grass", "Flower", "Moss", "Cactus", "Mushroom", "Log", "Litter"
		};
		constexpr std::array<std::string_view, STRATUM_COUNT> STRATUM_NAMES{"Canopy", "Understory", "Ground"};
		constexpr std::array<std::string_view, CROWN_SHAPE_COUNT> CROWN_NAMES{
			"Round", "Cone", "Umbrella", "Column", "Weeping"
		};
		constexpr std::array<std::string_view, LEAF_SHAPE_COUNT> LEAF_NAMES{
			"None", "Ovate", "Lobed", "Needle"
		};

		// The enumerator a name spells, over a table in enumerator order.
		template <class Enum, size_t Count>
		std::optional<Enum> Named(const std::array<std::string_view, Count> &names, std::string_view name) {
			const auto found = std::find(names.begin(), names.end(), name);
			if (found == names.end()) return std::nullopt;
			return static_cast<Enum>(found - names.begin());
		}

		constexpr SpeciesField Field(
			std::string_view group,
			std::string_view name,
			SpeciesFieldKind kind,
			float minimum,
			float maximum,
			std::string_view description,
			float *(*slot)(SpeciesRecipe &)
		) {
			return {group, name, kind, minimum, maximum, description, slot};
		}

		constexpr std::array FIELDS{
			Field(
				"Size",
				"Height",
				SpeciesFieldKind::Number,
				0.02f,
				80.0f,
				"Height of a full grown plant, in metres. A log's length.",
				[](SpeciesRecipe &r) { return &r.Height; }
			),
			Field(
				"Size",
				"Spread",
				SpeciesFieldKind::Number,
				0.02f,
				40.0f,
				"Radius of the crown, clump or cap, in metres.",
				[](SpeciesRecipe &r) { return &r.Spread; }
			),
			Field(
				"Size",
				"SizeVariation",
				SpeciesFieldKind::Number,
				0.0f,
				0.8f,
				"How much smaller or larger than average a plant may be.",
				[](SpeciesRecipe &r) { return &r.SizeVariation; }
			),
			Field(
				"Size",
				"CrownVariation",
				SpeciesFieldKind::Number,
				0.0f,
				1.0f,
				"How much the crowns of one tree or shrub differ from plant to plant: how wide, how deep and "
				"which green.",
				[](SpeciesRecipe &r) { return &r.CrownVariation; }
			),
			Field(
				"Size",
				"Stems",
				SpeciesFieldKind::Count,
				1.0f,
				24.0f,
				"How many stems rise from one root.",
				[](SpeciesRecipe &r) { return &r.Stems; }
			),
			Field(
				"Stem",
				"StemRadius",
				SpeciesFieldKind::Number,
				0.0005f,
				3.0f,
				"Radius of the stem above the root flare, in metres.",
				[](SpeciesRecipe &r) { return &r.StemRadius; }
			),
			Field(
				"Stem",
				"RootFlare",
				SpeciesFieldKind::Number,
				0.0f,
				3.0f,
				"How much wider the stem is where it meets the ground.",
				[](SpeciesRecipe &r) { return &r.RootFlare; }
			),
			Field(
				"Stem",
				"BareStem",
				SpeciesFieldKind::Number,
				0.0f,
				0.95f,
				"Share of the stem below the first branch.",
				[](SpeciesRecipe &r) { return &r.BareStem; }
			),
			Field(
				"Stem",
				"Lean",
				SpeciesFieldKind::Number,
				0.0f,
				60.0f,
				"Most the stem leans, in degrees.",
				[](SpeciesRecipe &r) { return &r.Lean; }
			),
			Field(
				"Stem",
				"Crook",
				SpeciesFieldKind::Number,
				0.0f,
				1.0f,
				"How crooked stems and branches are.",
				[](SpeciesRecipe &r) { return &r.Crook; }
			),
			Field(
				"Stem",
				"BarkColor",
				SpeciesFieldKind::Colour,
				0.0f,
				1.0f,
				"Colour of the bark, or of a cactus or mushroom's body.",
				[](SpeciesRecipe &r) { return &r.BarkColour.R; }
			),
			Field(
				"Stem",
				"BarkAccent",
				SpeciesFieldKind::Colour,
				0.0f,
				1.0f,
				"Colour of cracks, bands and shaded bark.",
				[](SpeciesRecipe &r) { return &r.BarkAccent.R; }
			),
			Field(
				"Stem",
				"BarkBanding",
				SpeciesFieldKind::Number,
				0.0f,
				1.0f,
				"Strength of dark rings across the bark, as on birch.",
				[](SpeciesRecipe &r) { return &r.BarkBanding; }
			),
			Field(
				"Stem",
				"Moss",
				SpeciesFieldKind::Number,
				0.0f,
				1.0f,
				"How much moss covers the bark, most on its upper sides and low down.",
				[](SpeciesRecipe &r) { return &r.Moss; }
			),
			Field(
				"Stem",
				"Swell",
				SpeciesFieldKind::Number,
				0.0f,
				4.0f,
				"How much wider the stem is at its belly, as on a tree that stores water.",
				[](SpeciesRecipe &r) { return &r.Swell; }
			),
			Field(
				"Stem",
				"SwellHeight",
				SpeciesFieldKind::Number,
				0.0f,
				1.0f,
				"Where the belly is, as a share of the stem below the first branch.",
				[](SpeciesRecipe &r) { return &r.SwellHeight; }
			),
			Field(
				"Stem",
				"Forks",
				SpeciesFieldKind::Count,
				0.0f,
				6.0f,
				"How often the stem parts and its arms part again, above `BareStem`.",
				[](SpeciesRecipe &r) { return &r.Forks; }
			),
			Field(
				"Stem",
				"ForkWays",
				SpeciesFieldKind::Count,
				2.0f,
				4.0f,
				"Arms at each fork.",
				[](SpeciesRecipe &r) { return &r.ForkWays; }
			),
			Field(
				"Stem",
				"WindLean",
				SpeciesFieldKind::Number,
				0.0f,
				1.0f,
				"How far the wind bent it over. All of a species lean the same way.",
				[](SpeciesRecipe &r) { return &r.WindLean; }
			),
			Field(
				"Roots",
				"RootCount",
				SpeciesFieldKind::Count,
				0.0f,
				16.0f,
				"Roots that stand above the ground around the stem.",
				[](SpeciesRecipe &r) { return &r.RootCount; }
			),
			Field(
				"Roots",
				"RootHeight",
				SpeciesFieldKind::Number,
				0.0f,
				0.9f,
				"Where the highest roots leave the stem, as a share of the height.",
				[](SpeciesRecipe &r) { return &r.RootHeight; }
			),
			Field(
				"Roots",
				"RootReach",
				SpeciesFieldKind::Number,
				0.0f,
				12.0f,
				"How far roots reach from the stem, in metres.",
				[](SpeciesRecipe &r) { return &r.RootReach; }
			),
			Field(
				"Roots",
				"RootWeb",
				SpeciesFieldKind::Number,
				0.0f,
				1.0f,
				"How far wood fills the space under a root: 0 is a stilt and 1 a buttress.",
				[](SpeciesRecipe &r) { return &r.RootWeb; }
			),
			Field(
				"Branches",
				"BranchCount",
				SpeciesFieldKind::Count,
				0.0f,
				160.0f,
				"Branches on the stem of a full grown plant. A cactus's arms.",
				[](SpeciesRecipe &r) { return &r.BranchCount; }
			),
			Field(
				"Branches",
				"BranchAngleLow",
				SpeciesFieldKind::Number,
				5.0f,
				150.0f,
				"Angle from the stem of the lowest branches, in degrees.",
				[](SpeciesRecipe &r) { return &r.BranchAngleLow; }
			),
			Field(
				"Branches",
				"BranchAngleHigh",
				SpeciesFieldKind::Number,
				5.0f,
				150.0f,
				"Angle from the stem of the highest branches, in degrees.",
				[](SpeciesRecipe &r) { return &r.BranchAngleHigh; }
			),
			Field(
				"Branches",
				"BranchDroop",
				SpeciesFieldKind::Number,
				0.0f,
				1.0f,
				"How much branches bend down under their weight.",
				[](SpeciesRecipe &r) { return &r.BranchDroop; }
			),
			Field(
				"Branches",
				"LightSeeking",
				SpeciesFieldKind::Number,
				0.0f,
				1.0f,
				"How much branches turn up toward the light.",
				[](SpeciesRecipe &r) { return &r.LightSeeking; }
			),
			Field(
				"Branches",
				"Whorl",
				SpeciesFieldKind::Count,
				0.0f,
				12.0f,
				"Branches that leave the stem at one height. Zero spirals them.",
				[](SpeciesRecipe &r) { return &r.Whorl; }
			),
			Field(
				"Branches",
				"TwigCount",
				SpeciesFieldKind::Count,
				0.0f,
				40.0f,
				"Twigs on a full length branch.",
				[](SpeciesRecipe &r) { return &r.TwigCount; }
			),
			Field(
				"Branches",
				"TwigLength",
				SpeciesFieldKind::Number,
				0.05f,
				2.0f,
				"Length of a twig as a share of its branch.",
				[](SpeciesRecipe &r) { return &r.TwigLength; }
			),
			Field(
				"Branches",
				"TwigDroop",
				SpeciesFieldKind::Number,
				0.0f,
				1.0f,
				"How much twigs hang, as on willow.",
				[](SpeciesRecipe &r) { return &r.TwigDroop; }
			),
			Field(
				"Branches",
				"Flatness",
				SpeciesFieldKind::Number,
				0.0f,
				1.0f,
				"How level branches, twigs and leaves lie, so that a crown falls into flat layers.",
				[](SpeciesRecipe &r) { return &r.Flatness; }
			),
			Field(
				"Leaves",
				"LeafCount",
				SpeciesFieldKind::Count,
				0.0f,
				12000.0f,
				"Leaves of a full grown plant at full detail, or fronds of a palm or fern.",
				[](SpeciesRecipe &r) { return &r.LeafCount; }
			),
			Field(
				"Leaves",
				"LeafLength",
				SpeciesFieldKind::Number,
				0.005f,
				8.0f,
				"Length of a leaf or frond, in metres.",
				[](SpeciesRecipe &r) { return &r.LeafLength; }
			),
			Field(
				"Leaves",
				"LeafWidth",
				SpeciesFieldKind::Number,
				0.02f,
				2.0f,
				"Width of a leaf as a share of its length.",
				[](SpeciesRecipe &r) { return &r.LeafWidth; }
			),
			Field(
				"Leaves",
				"LeafDroop",
				SpeciesFieldKind::Number,
				0.0f,
				1.0f,
				"How much leaves and fronds hang.",
				[](SpeciesRecipe &r) { return &r.LeafDroop; }
			),
			Field(
				"Leaves",
				"Tufted",
				SpeciesFieldKind::Number,
				0.0f,
				1.0f,
				"How far leaves gather in tufts at the ends of branches.",
				[](SpeciesRecipe &r) { return &r.Tufted; }
			),
			Field(
				"Leaves",
				"LeafColor",
				SpeciesFieldKind::Colour,
				0.0f,
				1.0f,
				"Colour of the leaves in summer.",
				[](SpeciesRecipe &r) { return &r.LeafColour.R; }
			),
			Field(
				"Leaves",
				"LeafAccent",
				SpeciesFieldKind::Colour,
				0.0f,
				1.0f,
				"Colour some leaves and all blade tips turn toward.",
				[](SpeciesRecipe &r) { return &r.LeafAccent.R; }
			),
			Field(
				"Leaves",
				"AutumnColor",
				SpeciesFieldKind::Colour,
				0.0f,
				1.0f,
				"Colour of the leaves in autumn, and of a dying plant.",
				[](SpeciesRecipe &r) { return &r.AutumnColour.R; }
			),
			Field(
				"Leaves",
				"Evergreen",
				SpeciesFieldKind::Number,
				0.0f,
				1.0f,
				"Share of the leaves and of the summer colour kept through winter.",
				[](SpeciesRecipe &r) { return &r.Evergreen; }
			),
			Field(
				"Leaves",
				"Translucency",
				SpeciesFieldKind::Number,
				0.0f,
				1.0f,
				"How much light shines through a leaf.",
				[](SpeciesRecipe &r) { return &r.Translucency; }
			),
			Field(
				"Blades",
				"BladeCount",
				SpeciesFieldKind::Count,
				0.0f,
				64.0f,
				"Blades in one clump, and leaves at the foot of a flower.",
				[](SpeciesRecipe &r) { return &r.BladeCount; }
			),
			Field(
				"Blades",
				"BladeWidth",
				SpeciesFieldKind::Number,
				0.001f,
				0.5f,
				"Width of a blade at its widest, in metres.",
				[](SpeciesRecipe &r) { return &r.BladeWidth; }
			),
			Field(
				"Blades",
				"BladeBend",
				SpeciesFieldKind::Number,
				0.0f,
				1.0f,
				"How far a blade arches over.",
				[](SpeciesRecipe &r) { return &r.BladeBend; }
			),
			Field(
				"Blades",
				"SeedHead",
				SpeciesFieldKind::Number,
				0.0f,
				1.0f,
				"Length of the seed head as a share of the height. Zero has none.",
				[](SpeciesRecipe &r) { return &r.SeedHead; }
			),
			Field(
				"Flowers",
				"FlowerCount",
				SpeciesFieldKind::Count,
				0.0f,
				64.0f,
				"Flower heads on one plant.",
				[](SpeciesRecipe &r) { return &r.FlowerCount; }
			),
			Field(
				"Flowers",
				"FlowerSpike",
				SpeciesFieldKind::Number,
				0.0f,
				1.0f,
				"Share of the stem the heads are spread along. Zero puts one on top of each stem.",
				[](SpeciesRecipe &r) { return &r.FlowerSpike; }
			),
			Field(
				"Flowers",
				"PetalCount",
				SpeciesFieldKind::Count,
				0.0f,
				34.0f,
				"Petals of one head.",
				[](SpeciesRecipe &r) { return &r.PetalCount; }
			),
			Field(
				"Flowers",
				"PetalLength",
				SpeciesFieldKind::Number,
				0.002f,
				1.0f,
				"Length of a petal, in metres.",
				[](SpeciesRecipe &r) { return &r.PetalLength; }
			),
			Field(
				"Flowers",
				"PetalWidth",
				SpeciesFieldKind::Number,
				0.05f,
				2.0f,
				"Width of a petal as a share of its length.",
				[](SpeciesRecipe &r) { return &r.PetalWidth; }
			),
			Field(
				"Flowers",
				"PetalCup",
				SpeciesFieldKind::Number,
				-60.0f,
				85.0f,
				"How far petals rise from flat, in degrees.",
				[](SpeciesRecipe &r) { return &r.PetalCup; }
			),
			Field(
				"Flowers",
				"PetalColor",
				SpeciesFieldKind::Colour,
				0.0f,
				1.0f,
				"Colour of the petals.",
				[](SpeciesRecipe &r) { return &r.PetalColour.R; }
			),
			Field(
				"Flowers",
				"PetalAccent",
				SpeciesFieldKind::Colour,
				0.0f,
				1.0f,
				"Colour some heads turn toward, so a patch is not one colour.",
				[](SpeciesRecipe &r) { return &r.PetalAccent.R; }
			),
			Field(
				"Flowers",
				"CenterColor",
				SpeciesFieldKind::Colour,
				0.0f,
				1.0f,
				"Colour of the middle of a head.",
				[](SpeciesRecipe &r) { return &r.CentreColour.R; }
			),
			Field(
				"Flowers",
				"CenterSize",
				SpeciesFieldKind::Number,
				0.0f,
				2.0f,
				"Radius of the middle as a share of a petal's length.",
				[](SpeciesRecipe &r) { return &r.CentreSize; }
			),
			Field(
				"Flowers",
				"BloomStart",
				SpeciesFieldKind::Number,
				0.0f,
				1.0f,
				"Season the flowers open: 0 spring, 0.25 summer, 0.5 autumn, 0.75 winter.",
				[](SpeciesRecipe &r) { return &r.BloomStart; }
			),
			Field(
				"Flowers",
				"BloomEnd",
				SpeciesFieldKind::Number,
				0.0f,
				1.0f,
				"Season the flowers close. Below `BloomStart` runs over the turn of the year.",
				[](SpeciesRecipe &r) { return &r.BloomEnd; }
			),
			Field(
				"Body",
				"Ribs",
				SpeciesFieldKind::Count,
				3.0f,
				32.0f,
				"Ribs around a cactus.",
				[](SpeciesRecipe &r) { return &r.Ribs; }
			),
			Field(
				"Body",
				"CapHeight",
				SpeciesFieldKind::Number,
				0.05f,
				2.0f,
				"Height of a mushroom's cap as a share of its radius.",
				[](SpeciesRecipe &r) { return &r.CapHeight; }
			),
			Field(
				"Niche",
				"Temperature",
				SpeciesFieldKind::Band,
				-60.0f,
				60.0f,
				"Temperatures it grows in, in degrees Celsius.",
				[](SpeciesRecipe &r) { return &r.Temperature.Minimum; }
			),
			Field(
				"Niche",
				"Moisture",
				SpeciesFieldKind::Band,
				0.0f,
				1.0f,
				"Moisture it grows in, from desert to swamp.",
				[](SpeciesRecipe &r) { return &r.Moisture.Minimum; }
			),
			Field(
				"Niche",
				"Fertility",
				SpeciesFieldKind::Band,
				0.0f,
				1.0f,
				"Fertility of the soil it grows in.",
				[](SpeciesRecipe &r) { return &r.Fertility.Minimum; }
			),
			Field(
				"Niche",
				"Slope",
				SpeciesFieldKind::Band,
				0.0f,
				90.0f,
				"Slopes it stands on, in degrees.",
				[](SpeciesRecipe &r) { return &r.Slope.Minimum; }
			),
			Field(
				"Niche",
				"Light",
				SpeciesFieldKind::Band,
				0.0f,
				1.0f,
				"Light it needs, from deep shade to open sky.",
				[](SpeciesRecipe &r) { return &r.Light.Minimum; }
			),
			Field(
				"Niche",
				"WaterDistance",
				SpeciesFieldKind::Band,
				-10.0f,
				10000.0f,
				"Height above the water it stands at, in metres. Below zero is under water.",
				[](SpeciesRecipe &r) { return &r.WaterDistance.Minimum; }
			),
			Field(
				"Placement",
				"Abundance",
				SpeciesFieldKind::Number,
				0.0f,
				16.0f,
				"How often it is chosen over species that suit a place as well.",
				[](SpeciesRecipe &r) { return &r.Abundance; }
			),
			Field(
				"Placement",
				"Spacing",
				SpeciesFieldKind::Number,
				0.0f,
				50.0f,
				"Least distance between two of its stratum, in metres.",
				[](SpeciesRecipe &r) { return &r.Spacing; }
			),
			Field(
				"Placement",
				"PatchSize",
				SpeciesFieldKind::Number,
				0.5f,
				1000.0f,
				"Width of the patches it gathers in, in metres.",
				[](SpeciesRecipe &r) { return &r.PatchSize; }
			),
			Field(
				"Placement",
				"PatchStrength",
				SpeciesFieldKind::Number,
				0.0f,
				1.0f,
				"How strongly it gathers in patches.",
				[](SpeciesRecipe &r) { return &r.PatchStrength; }
			),
			Field(
				"Placement",
				"Shade",
				SpeciesFieldKind::Number,
				0.0f,
				1.0f,
				"Share of the light its crown takes from the plants under it.",
				[](SpeciesRecipe &r) { return &r.Shade; }
			),
			Field(
				"Placement",
				"SlopeAlign",
				SpeciesFieldKind::Number,
				0.0f,
				1.0f,
				"How far it stands square to the slope instead of upright.",
				[](SpeciesRecipe &r) { return &r.SlopeAlign; }
			),
			Field(
				"Placement",
				"Sink",
				SpeciesFieldKind::Number,
				0.0f,
				5.0f,
				"How deep its root is set, in metres, so a slope shows no gap.",
				[](SpeciesRecipe &r) { return &r.Sink; }
			),
			Field(
				"Placement",
				"GroundTint",
				SpeciesFieldKind::Number,
				0.0f,
				1.0f,
				"How far its leaves take the colour of the ground cover around them.",
				[](SpeciesRecipe &r) { return &r.GroundTint; }
			),
			Field(
				"Placement",
				"Collision",
				SpeciesFieldKind::Number,
				0.0f,
				1.0f,
				"Radius of the solid trunk as a share of the stem. Zero is not solid.",
				[](SpeciesRecipe &r) { return &r.Collision; }
			),
			Field(
				"Wind",
				"Flexibility",
				SpeciesFieldKind::Number,
				0.0f,
				1.0f,
				"How far the wind bends it.",
				[](SpeciesRecipe &r) { return &r.Flexibility; }
			),
		};

		float SmoothStep(float t) {
			return t * t * (3.0f - 2.0f * t);
		}
	}

	std::string_view Describe(PlantForm form) {
		return FORM_NAMES[static_cast<size_t>(form)];
	}

	std::string_view Describe(Stratum stratum) {
		return STRATUM_NAMES[static_cast<size_t>(stratum)];
	}

	std::string_view Describe(CrownShape shape) {
		return CROWN_NAMES[static_cast<size_t>(shape)];
	}

	std::string_view Describe(LeafShape shape) {
		return LEAF_NAMES[static_cast<size_t>(shape)];
	}

	std::optional<PlantForm> PlantFormNamed(std::string_view name) {
		return Named<PlantForm>(FORM_NAMES, name);
	}

	std::optional<Stratum> StratumNamed(std::string_view name) {
		return Named<Stratum>(STRATUM_NAMES, name);
	}

	std::optional<CrownShape> CrownShapeNamed(std::string_view name) {
		return Named<CrownShape>(CROWN_NAMES, name);
	}

	std::optional<LeafShape> LeafShapeNamed(std::string_view name) {
		return Named<LeafShape>(LEAF_NAMES, name);
	}

	float Suitability(const NicheBand &band, float value) {
		if (!(value >= band.Minimum && value <= band.Maximum)) return 0.0f;
		if (value < band.Low) return SmoothStep((value - band.Minimum) / (band.Low - band.Minimum));
		if (value > band.High) return SmoothStep((band.Maximum - value) / (band.Maximum - band.High));
		return 1.0f;
	}

	std::span<const SpeciesField> SpeciesFields() {
		return FIELDS;
	}

	const SpeciesField *FindSpeciesField(std::string_view name) {
		const auto found = std::ranges::find(FIELDS, name, &SpeciesField::Name);
		return found == FIELDS.end() ? nullptr : &*found;
	}

	void ClampSpecies(SpeciesRecipe &recipe) {
		static const SpeciesRecipe DEFAULTS;
		for (const SpeciesField &field : FIELDS) {
			float *values = field.Slot(recipe);
			const float *defaults = field.Read(DEFAULTS);
			for (size_t index = 0; index < field.Width(); ++index) {
				float value = std::isfinite(values[index]) ? values[index] : defaults[index];
				if (field.Kind == SpeciesFieldKind::Count) value = std::round(value);
				// A band rises, so `Suitability` never divides by a negative width.
				const float floor = field.Kind == SpeciesFieldKind::Band && index > 0
										? std::max(field.Minimum, values[index - 1])
										: field.Minimum;
				values[index] = std::clamp(value, floor, field.Maximum);
			}
		}
		if (!IsSpeciesName(recipe.Name)) recipe.Name = DEFAULTS.Name;
	}

	bool IsSpeciesName(std::string_view name) {
		const auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
		if (name.empty() || name.size() > MAXIMUM_SPECIES_NAME || !letter(name.front())) return false;
		return std::ranges::all_of(name, [&](char c) {
			return letter(c) || (c >= '0' && c <= '9') || c == ' ' || c == '_' || c == '-' || c == '.';
		});
	}

	uint64_t SpeciesSignature(const SpeciesRecipe &recipe) {
		uint64_t signature = HashText(recipe.Name);
		for (const uint8_t choice :
			 {static_cast<uint8_t>(recipe.Form),
			  static_cast<uint8_t>(recipe.Layer),
			  static_cast<uint8_t>(recipe.Crown),
			  static_cast<uint8_t>(recipe.Leaf)})
			signature = Combine(signature, choice);
		for (const SpeciesField &field : FIELDS) {
			const float *values = field.Read(recipe);
			for (size_t index = 0; index < field.Width(); ++index)
				// Adding zero makes minus zero and zero one value.
				signature = Combine(signature, std::bit_cast<uint32_t>(values[index] + 0.0f));
		}
		return signature;
	}
}
