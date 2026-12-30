// Which plants stand where: the climate, chunks that meet without a seam, and
// ground that grows nothing.

#include <engine/testing/Suite.hpp>
#include <engine/vegetation/Biomes.hpp>
#include <engine/vegetation/Placement.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <random>
#include <set>

TEST_SUITE_ID("engine.vegetation.placement")
TEST_DEPENDS("engine.vegetation.species")

using namespace engine::vegetation;
using engine::core::Color3;
using engine::core::Vector2;
using engine::core::Vector3;

namespace {
	std::vector<SpeciesRecipe> SpeciesOf(std::string_view biome) {
		std::vector<SpeciesRecipe> species;
		for (const std::string_view name : FindBiome(biome)->Species)
			species.push_back(*FindBuiltInSpecies(name));
		return species;
	}

	struct Ground {
		float Slope = 0.0f;
		float Weight = 1.0f;
		Vector3 Offset{};
	};

	// One jittered site in each cell, the same for any area asked.
	std::vector<PlantSite>
	Sites(const PlacementArea &area, float spacing, uint64_t seed, const Ground &ground) {
		std::vector<PlantSite> sites;
		const float x0 = area.Minimum.X - ground.Offset.X;
		const float z0 = area.Minimum.Y - ground.Offset.Z;
		const float x1 = area.Maximum.X - ground.Offset.X;
		const float z1 = area.Maximum.Y - ground.Offset.Z;
		for (auto z = static_cast<int>(std::floor(z0 / spacing)); z <= static_cast<int>(z1 / spacing) + 1;
			 ++z)
			for (auto x = static_cast<int>(std::floor(x0 / spacing)); x <= static_cast<int>(x1 / spacing) + 1;
				 ++x) {
				std::seed_seq cell{static_cast<int>(seed), x, z};
				std::mt19937_64 random(cell);
				PlantSite site;
				site.Key = random();
				const float along = static_cast<float>(random() % 1000) / 1000.0f;
				const float across = static_cast<float>(random() % 1000) / 1000.0f;
				site.Position = {
					(static_cast<float>(x) + along) * spacing,
					0.0f,
					(static_cast<float>(z) + across) * spacing
				};
				const float slope = ground.Slope * 3.14159265f / 180.0f;
				site.Normal = {-std::sin(slope), std::cos(slope), 0.0f};
				site.Position.Y = site.Position.X * std::tan(slope);
				site.Position = site.Position + ground.Offset;
				// Thinned by the paint, as a mask's scatter is.
				if (static_cast<float>(random() % 1000) >= ground.Weight * 1000.0f) continue;
				site.Weight = ground.Weight;
				sites.push_back(site);
			}
		return sites;
	}

	std::vector<PlantInstance> Place(
		const std::vector<SpeciesRecipe> &species,
		const PlacementSettings &settings,
		const PlacementArea &area,
		const Ground &ground = {},
		bool cover = true
	) {
		// What each kind asks for and no more, so a margin cut too fine shows.
		const auto demands = DemandOf(species, settings.Density, cover);
		std::array<std::vector<PlantSite>, STRATUM_COUNT> sites;
		for (size_t stratum = 0; stratum < STRATUM_COUNT; ++stratum)
			if (demands[stratum].Spacing > 0.0f)
				sites[stratum] =
					Sites(area.Grown(demands[stratum].Margin), demands[stratum].Spacing, stratum + 1, ground);
		std::vector<PlantInstance> out;
		PlacePlants(species, settings, {sites[0], sites[1], sites[2]}, area, out, cover);
		return out;
	}

	bool SamePlant(const PlantInstance &a, const PlantInstance &b) {
		return a.Key == b.Key && a.Species == b.Species && a.Variant == b.Variant &&
			   a.Position == b.Position && a.Up == b.Up && a.Turn == b.Turn && a.Scale == b.Scale &&
			   a.Tint.R == b.Tint.R && a.Tint.G == b.Tint.G && a.Tint.B == b.Tint.B;
	}

	auto ByKey(const std::vector<PlantInstance> &plants) {
		std::map<std::pair<uint64_t, Stratum>, PlantInstance> keyed;
		for (const PlantInstance &plant : plants)
			keyed.emplace(std::pair{plant.Key, plant.Layer}, plant);
		return keyed;
	}
}

TEST_CASE("chunks placed alone make the same wood as one placed whole", "[vegetation][placement]") {
	const std::vector<SpeciesRecipe> species = SpeciesOf("Temperate Forest");
	PlacementSettings settings;
	settings.Seed = 9;
	const PlacementArea whole{{-32.0f, -32.0f}, {32.0f, 32.0f}};
	const auto all = ByKey(Place(species, settings, whole));
	REQUIRE(all.size() > 1000);

	std::vector<PlantInstance> pieces;
	for (int z = -2; z < 2; ++z)
		for (int x = -2; x < 2; ++x) {
			const Vector2 low{static_cast<float>(x) * 16.0f, static_cast<float>(z) * 16.0f};
			const auto piece = Place(species, settings, {low, {low.X + 16.0f, low.Y + 16.0f}});
			pieces.insert(pieces.end(), piece.begin(), piece.end());
		}
	const auto joined = ByKey(pieces);
	REQUIRE(pieces.size() == joined.size());
	REQUIRE(joined.size() == all.size());
	size_t different = 0;
	for (const auto &[key, plant] : all) {
		const auto other = joined.find(key);
		different += other == joined.end() || !SamePlant(plant, other->second) ? 1 : 0;
	}
	CHECK(different == 0);

	// No two shrubs are the same green.
	float count = 0.0f, sum = 0.0f, square = 0.0f;
	for (const auto &[key, plant] : all) {
		const float hue = std::log(
			plant.Tint.R * species[plant.Species].LeafColour.R /
			(plant.Tint.B * species[plant.Species].LeafColour.B)
		);
		if (species[plant.Species].Name != "Hazel") continue;
		++count, sum += hue, square += hue * hue;
	}
	const float spread = std::sqrt(square / count - sum / count * (sum / count));
	INFO("the hues of " << count << " hazels spread by " << spread);
	REQUIRE(count > 10.0f);
	CHECK(spread > 0.18f);

	// Without ground cover, the trees are the same trees, chunk by chunk too: a
	// server's trunks stand in what its clients draw.
	std::vector<PlantInstance> woody;
	for (int z = -2; z < 2; ++z)
		for (int x = -2; x < 2; ++x) {
			const Vector2 low{static_cast<float>(x) * 16.0f, static_cast<float>(z) * 16.0f};
			const auto piece = Place(species, settings, {low, {low.X + 16.0f, low.Y + 16.0f}}, {}, false);
			woody.insert(woody.end(), piece.begin(), piece.end());
		}
	const auto trees = ByKey(woody);
	CHECK(trees.size() > 10);
	CHECK(trees.size() == static_cast<size_t>(std::ranges::count_if(all, [](const auto &entry) {
			  return entry.second.Layer != Stratum::Ground;
		  })));
	for (const auto &[key, tree] : trees) {
		REQUIRE(tree.Layer != Stratum::Ground);
		REQUIRE(all.contains(key));
		REQUIRE(SamePlant(all.at(key), tree));
	}
}

TEST_CASE("plants keep their distance, thin out with paint and roll in height", "[vegetation][placement]") {
	const std::vector<SpeciesRecipe> species = SpeciesOf("Meadow");
	PlacementSettings settings;
	const PlacementArea area{{0.0f, 0.0f}, {24.0f, 24.0f}};
	const std::vector<PlantInstance> full = Place(species, settings, area);
	REQUIRE(full.size() > 1000);

	std::map<Stratum, std::vector<const PlantInstance *>> strata;
	for (const PlantInstance &plant : full) {
		CHECK(area.Grown(1.0f).Contains(plant.Position));
		strata[plant.Layer].push_back(&plant);
	}
	size_t crowded = 0;
	for (const auto &[layer, plants] : strata)
		for (size_t a = 0; a < plants.size(); ++a)
			for (size_t b = a + 1; b < std::min(plants.size(), a + 400); ++b) {
				const float apart =
					(species[plants[a]->Species].Spacing + species[plants[b]->Species].Spacing) * 0.5f;
				Vector3 between = plants[a]->Position - plants[b]->Position;
				between.Y = 0.0f;
				// Sinking along a leaning stem moves a root a little.
				crowded += between.Magnitude() < apart * 0.7f ? 1 : 0;
			}
	CHECK(crowded == 0);

	// Grass stands tall in one place and low in the next. Were each plant's size its
	// own, every square would average the same and the meadow would end like a lawn.
	std::map<std::pair<int, int>, std::pair<float, float>> squares;
	float sum = 0.0f;
	for (const PlantInstance *plant : strata[Stratum::Ground]) {
		CHECK(plant->Scale <= 1.0f + species[plant->Species].SizeVariation);
		auto &[scale, count] =
			squares[{static_cast<int>(plant->Position.X / 2.0f), static_cast<int>(plant->Position.Z / 2.0f)}];
		scale += plant->Scale;
		count += 1.0f;
		sum += plant->Scale;
	}
	std::vector<float> heights;
	for (const auto &[at, square] : squares)
		heights.push_back(square.first / square.second);
	std::ranges::sort(heights);
	const float low = heights[heights.size() / 10];
	const float high = heights[heights.size() * 9 / 10];
	const float mean = sum / static_cast<float>(strata[Stratum::Ground].size());
	INFO("low " << low << ", high " << high << ", mean " << mean << " of " << heights.size() << " squares");
	CHECK(high > low * 1.4f);
	CHECK(std::abs(mean - 0.95f) < 0.12f);

	CHECK(Place(species, settings, area, {.Weight = 0.0f}).empty());
	CHECK(Place({}, settings, area).empty());
	settings.Density = 0.0f;
	CHECK(Place(species, settings, area).empty());
	settings.Density = 1.0f;

	// Nothing in the meadow roots on a cliff.
	CHECK(Place(species, settings, area, {.Slope = 80.0f}).empty());
	// Nothing at all under water.
	settings.Climate.WaterLevel = 50.0f;
	CHECK(Place(species, settings, area).empty());
}

TEST_CASE("half the paint is half the plants, in a wood as in a meadow", "[vegetation][placement]") {
	PlacementSettings settings;
	settings.Climate.Temperature = 12.0f;
	settings.Climate.Moisture = 0.6f;
	const auto stands = [&](std::string_view biome, float side, float weight) {
		const bool cover = biome == "Meadow";
		std::array<float, STRATUM_COUNT> count{};
		for (const PlantInstance &plant :
			 Place(SpeciesOf(biome), settings, {{0.0f, 0.0f}, {side, side}}, {.Weight = weight}, cover))
			count[static_cast<size_t>(plant.Layer)] += 1.0f;
		return count;
	};
	// Crowding thins a full stand far more than a sparse one, which would leave
	// faint paint nearly as full as fresh paint.
	const auto check = [&](std::string_view biome, float side, Stratum stratum) {
		const auto layer = static_cast<size_t>(stratum);
		const float full = stands(biome, side, 1.0f)[layer];
		REQUIRE(full > 100.0f);
		for (const float weight : {0.08f, 0.5f}) {
			const float share = stands(biome, side, weight)[layer] / full;
			INFO(
				biome << " stratum " << layer << ": " << full << " plants, weight " << weight << " grew "
					  << share
			);
			CHECK(std::abs(share - weight) < 0.15f);
		}
	};
	check("Temperate Forest", 128.0f, Stratum::Canopy);
	check("Boreal Forest", 128.0f, Stratum::Canopy);
	check("Meadow", 24.0f, Stratum::Ground);
}

TEST_CASE("woods climb a mountain as far as they do in the real world", "[vegetation][placement]") {
	const std::vector<SpeciesRecipe> species = SpeciesOf("Temperate Forest");
	const auto trees = [&](float height, float lapse) {
		PlacementSettings settings;
		settings.Climate.LapseRate = lapse;
		const auto plants = Place(
			species, settings, {{0.0f, 0.0f}, {128.0f, 128.0f}}, {.Offset = {0.0f, height, 0.0f}}, false
		);
		return std::ranges::count(plants, Stratum::Canopy, &PlantInstance::Layer);
	};
	const float usual = ClimateSettings{}.LapseRate;
	const auto low = trees(0.0f, usual), high = trees(600.0f, usual), peak = trees(5000.0f, usual);
	INFO(low << " trees at the sea, " << high << " at 600 m, " << peak << " at 5000 m");
	REQUIRE(low > 40);
	CHECK(high > low / 2);
	CHECK(peak < low / 4);
	// A small hill gets a tree line of its own from a higher rate.
	CHECK(trees(600.0f, 10.0f * usual) < low / 20);
}

TEST_CASE("the climate decides which species win", "[vegetation][placement]") {
	const std::vector<SpeciesRecipe> species = SpeciesOf("Temperate Forest");
	const PlacementArea area{{0.0f, 0.0f}, {32.0f, 32.0f}};
	const auto census = [&](float temperature, float moisture) {
		PlacementSettings settings;
		settings.Climate.Temperature = temperature;
		settings.Climate.Moisture = moisture;
		settings.Climate.TemperatureVariation = settings.Climate.MoistureVariation = 0.0f;
		std::set<uint16_t> kinds;
		for (const PlantInstance &plant : Place(species, settings, area))
			kinds.insert(plant.Species);
		return kinds;
	};
	const auto mild = census(13.0f, 0.6f);
	CHECK(mild.size() >= 4);
	CHECK(census(55.0f, 0.02f).size() < mild.size());
	CHECK(census(13.0f, 0.6f) == mild);

	// It is colder up high, drier facing the sun, and wet by the water.
	ClimateSettings climate;
	climate.WaterLevel = 0.0f;
	const Vector3 up{0.0f, 1.0f, 0.0f};
	const ClimateSample low = SampleClimate(climate, {40.0, 20.0, 7.0}, up);
	const ClimateSample high = SampleClimate(climate, {40.0, 420.0, 7.0}, up);
	CHECK(high.Temperature == Catch::Approx(low.Temperature - 2.6f).margin(0.01));
	ClimateSettings toy = climate;
	toy.LapseRate = 24.0f;
	CHECK(
		SampleClimate(toy, {40.0, 420.0, 7.0}, up).Temperature ==
		Catch::Approx(SampleClimate(toy, {40.0, 20.0, 7.0}, up).Temperature - 96.0f).margin(0.01)
	);
	const Vector3 south = Vector3{0.0f, 1.0f, 1.0f}.Unit();
	const Vector3 north = Vector3{0.0f, 1.0f, -1.0f}.Unit();
	CHECK(
		SampleClimate(climate, {40.0, 20.0, 7.0}, south).Temperature >
		SampleClimate(climate, {40.0, 20.0, 7.0}, north).Temperature
	);
	CHECK(SampleClimate(climate, {40.0, 0.5, 7.0}, up).Moisture > low.Moisture);
	CHECK(low.WaterDistance == 20.0f);
	CHECK(SampleClimate(climate, {40.0, 20.0, 7.0}, south).Slope == Catch::Approx(45.0f).margin(0.02));
	CHECK(SlopeOf(up) == Catch::Approx(0.0f).margin(0.02));
}

// The wind of a tree line blows one way, and nothing else about where plants stand follows from it.
TEST_CASE("what the wind has bent leans one way, and other plants turn any way", "[vegetation][placement]") {
	std::vector<SpeciesRecipe> species{*FindBuiltInSpecies("Wind Spruce"), *FindBuiltInSpecies("Spruce")};
	for (SpeciesRecipe &recipe : species) {
		recipe.Temperature = {-60.0f, -50.0f, 50.0f, 60.0f};
		recipe.Moisture = recipe.Fertility = recipe.Light = {0.0f, 0.0f, 1.0f, 1.0f};
	}
	const PlacementArea area{{-60.0f, -60.0f}, {60.0f, 60.0f}};
	PlacementSettings settings;
	settings.Seed = 5;
	const std::vector<PlantInstance> bent = Place(species, settings, area);
	std::array<float, 2> least{1.0f, 1.0f}, most{};
	std::array<size_t, 2> count{};
	for (const PlantInstance &plant : bent) {
		least[plant.Species] = std::min(least[plant.Species], plant.Turn);
		most[plant.Species] = std::max(most[plant.Species], plant.Turn);
		++count[plant.Species];
	}
	REQUIRE(count[0] > 20);
	REQUIRE(count[1] > 20);
	CHECK(most[0] - least[0] < 0.3f);
	CHECK(most[1] - least[1] > 0.7f);
	// The same places without the wind.
	species[0].WindLean = 0.0f;
	const std::vector<PlantInstance> calm = Place(species, settings, area);
	REQUIRE(calm.size() == bent.size());
	for (size_t index = 0; index < calm.size(); ++index) {
		CHECK(calm[index].Position == bent[index].Position);
		CHECK(calm[index].Scale == bent[index].Scale);
	}
}

TEST_CASE("moving the world's origin moves the plants and changes none", "[vegetation][placement]") {
	const std::vector<SpeciesRecipe> species = SpeciesOf("Meadow");
	PlacementSettings here;
	const PlacementArea area{{0.0f, 0.0f}, {16.0f, 16.0f}};
	const auto before = Place(species, here, area);
	const Vector3 step{-1024.0f, 0.0f, 2048.0f};
	PlacementSettings there = here;
	there.Zero = {1024.0, 0.0, -2048.0};
	const auto after =
		Place(species, there, {{step.X, step.Z}, {step.X + 16.0f, step.Z + 16.0f}}, {.Offset = step});
	// Sites land on other floats there, so a pair at the very edge of its spacing
	// may be decided the other way.
	const auto old = ByKey(before);
	const auto now = ByKey(after);
	size_t kept = 0;
	for (const auto &[key, plant] : old) {
		const auto same = now.find(key);
		if (same == now.end() || same->second.Species != plant.Species) continue;
		++kept;
		CHECK((same->second.Position - plant.Position - step).Magnitude() < 0.001f);
	}
	CHECK(kept >= old.size() * 0.995);
}

TEST_CASE("ground colours are mixed as an eye sees them", "[vegetation][placement]") {
	const Color3 green = Color3::FromRGB(40, 150, 40);
	const Color3 straw = Color3::FromRGB(210, 190, 110);
	const Color3 middle = MixPerceptual(green, straw, 0.5f);
	CHECK(MixPerceptual(green, straw, 0.0f).R == green.R);
	CHECK(MixPerceptual(green, straw, 1.0f).G == straw.G);
	CHECK(middle.R > green.R);
	CHECK(middle.R < straw.R);
	// Linear light would put the middle much brighter than halfway to an eye.
	CHECK(middle.G < (green.G + straw.G) * 0.5f);

	const GroundPalette palette;
	ClimateSample wet{.Temperature = 14.0f, .Moisture = 0.7f, .Fertility = 0.8f};
	ClimateSample dry = wet;
	dry.Moisture = 0.02f;
	double wetRed = 0.0, dryRed = 0.0, wetGreen = 0.0, dryGreen = 0.0;
	for (int step = 0; step < 200; ++step) {
		const engine::world::WorldPoint place{step * 3.7, 0.0, step * 1.9};
		const Color3 lush = GroundColour(palette, wet, 1.0f, place, 3);
		const Color3 parched = GroundColour(palette, dry, 1.0f, place, 3);
		wetRed += lush.R, wetGreen += lush.G, dryRed += parched.R, dryGreen += parched.G;
		const Color3 beside = GroundColour(palette, wet, 1.0f, {place.X + 0.05, 0.0, place.Z}, 3);
		CHECK(
			std::abs(beside.R - lush.R) + std::abs(beside.G - lush.G) + std::abs(beside.B - lush.B) < 0.02f
		);
	}
	CHECK(dryRed / dryGreen > wetRed / wetGreen * 1.2);
}

TEST_CASE("dark summer leaves turn to autumn within what a tint can do", "[vegetation][placement]") {
	SpeciesRecipe oak = *FindBuiltInSpecies("Oak");
	oak.LeafColour = Color3::FromRGB(36, 52, 15);
	oak.LeafAccent = Color3::FromRGB(66, 86, 31);
	oak.AutumnColour = Color3::FromRGB(168, 96, 42);
	oak.Evergreen = 0.0f;
	CHECK(InSeason(oak, 0.25f).LeafColour.R == oak.LeafColour.R);

	const float season = 0.6f;
	const std::vector<SpeciesRecipe> autumn{InSeason(oak, season)};
	PlacementSettings settings;
	settings.Season = season;
	const auto plants = Place(autumn, settings, {{0.0f, 0.0f}, {120.0f, 120.0f}});
	REQUIRE(plants.size() > 20);
	size_t red = 0;
	for (const PlantInstance &plant : plants) {
		// The most a plant of a field can be brighter than its mesh.
		const float r = autumn[0].LeafColour.R * std::min(plant.Tint.R, 2.0f);
		const float g = autumn[0].LeafColour.G * std::min(plant.Tint.G, 2.0f);
		red += r > g * 1.2f ? 1 : 0;
	}
	CHECK(red > plants.size() * 9 / 10);

	// A tree that keeps its leaves keeps their colour.
	oak.Evergreen = 1.0f;
	CHECK(InSeason(oak, season).LeafColour.G == oak.LeafColour.G);
}
