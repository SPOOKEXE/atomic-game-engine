// Species made up from a seed: inside every bound, the same bits everywhere, another wood on
// another world, and trunks that are solid where their wood is drawn.

#include <engine/testing/Suite.hpp>
#include <engine/vegetation/Biomes.hpp>
#include <engine/vegetation/Growth.hpp>
#include <engine/vegetation/Invented.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <bitset>
#include <cmath>
#include <set>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.vegetation.invented")
TEST_DEPENDS("engine.vegetation.growth")

using namespace engine::vegetation;
using engine::core::Vector3;

namespace {
	// The bits of every field, in the order of the table. `SpeciesSignature` may change with the engine.
	uint64_t BitsOf(SpeciesRecipe recipe) {
		uint64_t hash = 0xcbf29ce484222325ull;
		const auto add = [&](uint64_t value) { hash = (hash ^ value) * 0x100000001b3ull; };
		for (const char letter : recipe.Name)
			add(static_cast<uint8_t>(letter));
		for (float SpeciesRecipe::*field :
			 {&SpeciesRecipe::Height,	   &SpeciesRecipe::Spread,	   &SpeciesRecipe::StemRadius,
			  &SpeciesRecipe::BareStem,	   &SpeciesRecipe::Lean,	   &SpeciesRecipe::Crook,
			  &SpeciesRecipe::Swell,	   &SpeciesRecipe::Forks,	   &SpeciesRecipe::ForkWays,
			  &SpeciesRecipe::RootReach,   &SpeciesRecipe::Flatness,   &SpeciesRecipe::BranchCount,
			  &SpeciesRecipe::LeafCount,   &SpeciesRecipe::LeafLength, &SpeciesRecipe::Spacing,
			  &SpeciesRecipe::PetalLength, &SpeciesRecipe::BladeWidth, &SpeciesRecipe::Moss,
			  &SpeciesRecipe::Evergreen,   &SpeciesRecipe::PatchSize,  &SpeciesRecipe::Sink})
			add(std::bit_cast<uint32_t>(recipe.*field));
		for (engine::core::Color3 SpeciesRecipe::*field :
			 {&SpeciesRecipe::BarkColour,
			  &SpeciesRecipe::BarkAccent,
			  &SpeciesRecipe::LeafColour,
			  &SpeciesRecipe::LeafAccent,
			  &SpeciesRecipe::AutumnColour,
			  &SpeciesRecipe::PetalColour,
			  &SpeciesRecipe::PetalAccent,
			  &SpeciesRecipe::CentreColour})
			for (const float channel : {(recipe.*field).R, (recipe.*field).G, (recipe.*field).B})
				add(std::bit_cast<uint32_t>(channel));
		return hash;
	}

	// How wide a species is at 24 heights, as a share of its own height and with the gaps left out:
	// the mean of four plants that start at `seed`.
	using Outline = std::array<float, 24>;
	Outline OutlineOf(const SpeciesRecipe &recipe, uint64_t seed) {
		Outline outline{};
		for (uint64_t each = seed; each < seed + 4; ++each) {
			const Plant plant = GrowPlant(recipe, {.Seed = each});
			std::bitset<24 * 48> cells;
			const PlantMesh &mesh = plant.Levels[2];
			const float cell = plant.Maximum.Y / 24.0f;
			for (size_t index = 0; index + 2 < mesh.Indices.size(); index += 3) {
				const Vector3 a = mesh.Vertices[mesh.Indices[index]].Position;
				const Vector3 b = mesh.Vertices[mesh.Indices[index + 1]].Position;
				const Vector3 c = mesh.Vertices[mesh.Indices[index + 2]].Position;
				for (int i = 0; i <= 4; ++i)
					for (int j = 0; j <= 4 - i; ++j) {
						const Vector3 at = a + (b - a) * (float(i) / 4.0f) + (c - a) * (float(j) / 4.0f);
						const int x = int(std::floor(at.X / cell)) + 24, y = int(std::floor(at.Y / cell));
						if (x >= 0 && x < 48 && y >= 0 && y < 24) cells.set(size_t(y * 48 + x));
					}
			}
			for (size_t cellAt = 0; cellAt < cells.size(); ++cellAt)
				outline[cellAt / 48] += cells[cellAt] ? 1.0f / (4.0f * 24.0f) : 0.0f;
		}
		return outline;
	}
	float Apart(const Outline &one, const Outline &other) {
		float sum = 0.0f;
		for (size_t row = 0; row < one.size(); ++row)
			sum += std::abs(one[row] - other[row]) / float(one.size());
		return sum;
	}

	bool WithinBudget(const Plant &plant) {
		for (size_t level = 0; level < PLANT_LEVELS; ++level) {
			const size_t count = plant.Levels[level].Triangles();
			if (count == 0 || count > PLANT_TRIANGLES[level]) return false;
		}
		return std::isfinite(plant.Maximum.Y + plant.Minimum.Y + plant.Maximum.X) && plant.Maximum.Y > 0.0f;
	}

	// Metres from a point to the skin of the nearest cylinder, below zero inside of it.
	float OutsideOf(const std::vector<Trunk> &trunks, const Vector3 &point) {
		float nearest = 1e9f;
		for (const Trunk &trunk : trunks) {
			const float along = std::clamp((point - trunk.Foot).Dot(trunk.Along), 0.0f, trunk.Height);
			nearest =
				std::min(nearest, (point - trunk.Foot - trunk.Along * along).Magnitude() - trunk.Radius);
		}
		return nearest;
	}
}

TEST_CASE("a thousand worlds have sound species in every biome", "[vegetation][invented]") {
	size_t biomes = 0;
	for (const Biome &biome : BuiltInBiomes()) {
		INFO(biome.Name);
		const uint32_t count = InventedSpeciesCount(biome.Name);
		CHECK((count > 0) == !biome.Planet.empty());
		if (count == 0) {
			CHECK_FALSE(InventSpecies(1, biome.Name, 0));
			continue;
		}
		++biomes;
		size_t moved = 0, hidden = 0, cold = 0, odd = 0, kinds = 0;
		for (uint64_t seed = 0; seed < 1000; ++seed) {
			Stratum last = Stratum::Canopy;
			for (uint32_t number = 0; number < count; ++number) {
				const auto species = InventSpecies(seed * 0x9e3779b97f4a7c15ull, biome.Name, number);
				REQUIRE(species);
				SpeciesRecipe clamped = *species;
				ClampSpecies(clamped);
				moved += clamped == *species && IsSpeciesName(species->Name) ? 0 : 1;
				hidden += Suitability(species->Light, 0.8f) > 0.0f ? 0 : 1;
				const float warm = (species->Temperature.Low + species->Temperature.High) * 0.5f;
				cold += Suitability(species->Temperature, warm) == 1.0f ? 0 : 1;
				// Trees, then shrubs, then what covers the ground.
				kinds += species->Layer >= last ? 0 : 1;
				last = species->Layer;
				// Strangeness is for the eye alone.
				const auto strange = InventSpecies(seed * 0x9e3779b97f4a7c15ull, biome.Name, number, 1.0f);
				odd += strange && strange->Height == species->Height &&
							   strange->Spacing == species->Spacing && strange->Name == species->Name &&
							   strange->Moisture == species->Moisture &&
							   !(strange->LeafColour == species->LeafColour)
						   ? 0
						   : 1;
			}
			kinds += InventSpecies(seed, biome.Name, 0)->Layer == Stratum::Canopy ? 0 : 1;
		}
		CHECK(moved == 0);
		CHECK(hidden == 0);
		CHECK(cold == 0);
		CHECK(kinds == 0);
		CHECK(odd == 0);
	}
	CHECK(biomes == 13);
	CHECK_FALSE(InventSpecies(1, "Nowhere", 0));
	CHECK(InventedSpeciesCount("Nowhere") == 0);
	// Numbers beyond any sense are clamped and not grown.
	CHECK(*InventSpecies(3, "Savanna", 1, 9.0f) == *InventSpecies(3, "Savanna", 1, 1.0f));
	CHECK(*InventSpecies(3, "Savanna", 1, NAN) == *InventSpecies(3, "Savanna", 1, 0.0f));
	CHECK(InventSpecies(~0ull, "Savanna", ~0u));

	// No two of a world have the same name, nor that of a species the engine has.
	for (const uint64_t seed : {0ull, 1ull, 77ull, 0xffffffffffffffffull}) {
		std::set<std::string> names;
		for (const SpeciesRecipe &recipe : BuiltInSpecies())
			names.insert(recipe.Name);
		size_t twice = 0;
		for (const Biome &biome : BuiltInBiomes())
			for (uint32_t number = 0; number < 32 && InventedSpeciesCount(biome.Name) > 0; ++number)
				twice += names.insert(InventSpecies(seed, biome.Name, number)->Name).second ? 0 : 1;
		CHECK(twice == 0);
	}
}

// Every machine that knows a seed grows the same wood from it, and none is told of it.
TEST_CASE("a seed gives the same species to the bit on every machine", "[vegetation][invented]") {
	uint64_t hash = 0;
	for (const Biome &biome : BuiltInBiomes())
		for (uint64_t seed = 0; seed < 50; ++seed)
			for (uint32_t number = 0; number < InventedSpeciesCount(biome.Name); ++number)
				for (const float strangeness : {0.0f, 0.4f, 1.0f})
					hash = hash * 0x100000001b3ull ^
						   BitsOf(*InventSpecies(seed * 1234567891011ull, biome.Name, number, strangeness));
	// A change of a table changes the woods of every world that is saved as a seed alone.
	CHECK(hash == 0x5b0beebdb17ed904ull);
}

TEST_CASE("another seed has another wood", "[vegetation][invented]") {
	for (const Biome &biome : BuiltInBiomes()) {
		if (InventedSpeciesCount(biome.Name) == 0) continue;
		INFO(biome.Name);
		constexpr size_t WORLDS = 10;
		std::vector<Outline> outlines;
		std::vector<engine::core::Color3> greens;
		// How far apart two groves of one species are.
		float own = 0.0f;
		for (uint64_t seed = 0; seed < WORLDS; ++seed) {
			for (uint32_t number = 0; number < InventedSpeciesCount(biome.Name); ++number) {
				const SpeciesRecipe species = *InventSpecies(seed, biome.Name, number);
				// Earth has no leaf that is more red or blue than it is green. Olives come near.
				CHECK(species.LeafColour.G >= species.LeafColour.R * 0.9f);
				CHECK(species.LeafColour.G > species.LeafColour.B);
				CHECK(WithinBudget(GrowPlant(species, {.Seed = seed})));
			}
			const SpeciesRecipe tree = *InventSpecies(seed, biome.Name, 0);
			outlines.push_back(OutlineOf(tree, 1));
			own += Apart(outlines.back(), OutlineOf(tree, 5)) / float(WORLDS);
			greens.push_back(tree.LeafColour);
		}
		// Of all pairs of worlds, how many have the same outline and the same green, whatever their size.
		constexpr float SAME = 0.05f;
		size_t pairs = 0, alike = 0, faded = 0;
		float all = 0.0f;
		for (size_t a = 0; a < WORLDS; ++a)
			for (size_t b = a + 1; b < WORLDS; ++b) {
				++pairs;
				const float apart = Apart(outlines[a], outlines[b]);
				all += apart;
				alike += apart < SAME ? 1 : 0;
				const engine::core::Color3 one = greens[a], other = greens[b];
				faded +=
					std::abs(one.R - other.R) + std::abs(one.G - other.G) + std::abs(one.B - other.B) < 0.01f
						? 1
						: 0;
			}
		INFO(own << " apart within a species, " << all / float(pairs) << " between worlds");
		CHECK(alike * 5 <= pairs);
		CHECK(all / float(pairs) > own * 3.0f);
		CHECK(faded * 5 <= pairs);
	}
}

// Whoever leans on a tree touches its bark: what is drawn of a stem is solid there, and nothing
// is solid where there is no wood.
TEST_CASE("a trunk is solid where its wood is drawn", "[vegetation][invented][trunks]") {
	std::vector<SpeciesRecipe> all;
	for (const SpeciesRecipe &recipe : BuiltInSpecies())
		all.push_back(recipe);
	for (const Biome &biome : BuiltInBiomes())
		for (uint64_t seed = 0; seed < 4; ++seed)
			for (uint32_t number = 0; number < std::min(InventedSpeciesCount(biome.Name), 3u); ++number)
				all.push_back(*InventSpecies(seed, biome.Name, number, seed == 3 ? 1.0f : 0.0f));
	size_t leaning = 0, forked = 0, swollen = 0, stilted = 0, walled = 0;
	for (SpeciesRecipe recipe : all) {
		if (recipe.Form != PlantForm::Tree && recipe.Form != PlantForm::Palm) continue;
		// A twig that hangs low is not solid. Without them all wood is stem, arm or root, but the arms
		// of a fork depend on what they carry.
		if (recipe.Forks < 1.0f) recipe.BranchCount = 0.0f;
		for (const uint64_t seed : {3, 4}) {
			INFO(recipe.Name << " " << seed);
			const GrowthRequest request{.Seed = seed};
			const std::vector<Trunk> trunks = TrunksOf(recipe, request, 1.0f);
			CHECK(!trunks.empty());
			CHECK(trunks.size() <= 24);
			const bool roots = recipe.RootCount >= 1.0f;
			leaning += std::abs(trunks.front().Along.Y) < 0.985f ? 1 : 0;
			forked += recipe.Forks >= 1.0f ? 1 : 0;
			swollen += recipe.Swell > 0.5f ? 1 : 0;
			stilted += roots && recipe.RootWeb < 0.5f ? 1 : 0;
			walled += roots && recipe.RootWeb >= 0.5f ? 1 : 0;

			const Plant plant = GrowPlant(recipe, request);
			const float clear = recipe.BranchCount > 0.0f ? recipe.Height * recipe.BareStem * 0.85f : 3.0f;
			const float top = std::min({3.0f, clear, recipe.Height * 0.6f});
			size_t wood = 0, open = 0;
			std::vector<Vector3> skin;
			for (const PlantVertex &vertex : plant.Levels[0].Vertices) {
				if (vertex.Tissue != PlantTissue::Wood || vertex.Position.Y > 3.6f) continue;
				skin.push_back(vertex.Position);
				// The flare at the foot and the walls of buttresses stand out of what is solid.
				if (vertex.Position.Y < std::min(0.35f, top * 0.4f) + recipe.StemRadius * 0.8f ||
					vertex.Position.Y > top || (roots && recipe.RootWeb >= 0.5f))
					continue;
				++wood;
				const float thick = recipe.StemRadius * (1.0f + recipe.Swell);
				open += OutsideOf(trunks, vertex.Position) > 0.1f + 0.45f * thick ? 1 : 0;
			}
			INFO(open << " of " << wood << " corners of wood below " << top << " m are not solid");
			CHECK(open * (roots ? 9 : 50) <= wood);
			// The axis of what is solid runs inside wood.
			size_t empty = 0, looked = 0;
			for (const Trunk &trunk : trunks)
				for (const float share : {0.1f, 0.5f, 0.9f}) {
					const Vector3 at = trunk.Foot + trunk.Along * (trunk.Height * share);
					if (at.Y < 0.0f || at.Y > 3.0f) continue;
					++looked;
					float nearest = 1e9f;
					for (const Vector3 &point : skin)
						nearest = std::min(nearest, (point - at).Magnitude());
					empty += nearest > trunk.Radius * 1.5f + 0.35f ? 1 : 0;
				}
			INFO(empty << " of " << looked << " places inside of what is solid have no wood");
			CHECK(empty == 0);
		}
	}
	CHECK(leaning >= 5);
	CHECK(forked >= 10);
	CHECK(swollen >= 10);
	CHECK(stilted >= 5);
	CHECK(walled >= 5);
}

// Whole woods, so the slow run alone has it.
TEST_CASE("a thousand worlds stay inside the triangles of a plant", "[.][slow][vegetation][invented]") {
	for (const Biome &biome : BuiltInBiomes()) {
		INFO(biome.Name);
		size_t over = 0;
		for (uint64_t seed = 0; seed < 1000 && InventedSpeciesCount(biome.Name) > 0; ++seed) {
			const auto number = static_cast<uint32_t>(seed % 6);
			const SpeciesRecipe recipe =
				*InventSpecies(seed, biome.Name, number, seed % 4 == 0 ? 1.0f : 0.0f);
			over += WithinBudget(GrowPlant(recipe, {.Seed = seed})) ? 0 : 1;
		}
		CHECK(over == 0);
	}
}
