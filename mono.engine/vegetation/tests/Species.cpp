// Recipes: the built-in library, the JSON a species is saved as, and text from
// somebody hostile.

#include <engine/testing/Suite.hpp>
#include <engine/vegetation/Biomes.hpp>
#include <engine/vegetation/Species.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <set>
#include <string>

TEST_SUITE_ID("engine.vegetation.species")

using namespace engine::vegetation;

TEST_CASE("every shipped species is in range, named once and used by a biome", "[vegetation][species]") {
	REQUIRE(BuiltInSpecies().size() >= 20);
	std::set<std::string> names;
	for (const SpeciesRecipe &recipe : BuiltInSpecies()) {
		INFO(recipe.Name);
		CHECK(IsSpeciesName(recipe.Name));
		CHECK(names.insert(recipe.Name).second);
		SpeciesRecipe clamped = recipe;
		ClampSpecies(clamped);
		CHECK(clamped == recipe);
	}
	CHECK(std::ranges::is_sorted(BuiltInSpecies(), {}, &SpeciesRecipe::Name));

	std::set<std::string> grown;
	for (const Biome &biome : BuiltInBiomes()) {
		INFO(biome.Name);
		CHECK(FindBiome(biome.Name) == &biome);
		for (const auto &list : {biome.Species, biome.Planet}) {
			std::set<Stratum> strata;
			for (const std::string_view name : list) {
				INFO(name);
				const SpeciesRecipe *recipe = FindBuiltInSpecies(name);
				REQUIRE(recipe != nullptr);
				strata.insert(recipe->Layer);
				grown.emplace(name);
			}
			// Nothing at all grows on ice.
			CHECK(strata.contains(Stratum::Ground) == (biome.Name != "Ice"));
		}
	}
	CHECK(grown == names);
	CHECK(FindBiome("Moon") == nullptr);
	CHECK(FindBuiltInSpecies("Triffid") == nullptr);
}

TEST_CASE("a recipe is written, read back and overlaid", "[vegetation][species]") {
	for (const SpeciesRecipe &recipe : BuiltInSpecies()) {
		INFO(recipe.Name);
		SpeciesRecipe read;
		REQUIRE(ReadSpecies(WriteSpecies(recipe), read) == "");
		CHECK(WriteSpecies(read) == WriteSpecies(recipe));
		CHECK(read.Name == recipe.Name);
		// Colours are written as eight-bit sRGB, everything else exactly.
		for (const SpeciesField &field : SpeciesFields())
			for (size_t index = 0; index < field.Width(); ++index)
				CHECK(field.Read(read)[index] == Catch::Approx(field.Read(recipe)[index]).margin(0.005));
	}

	// Text that names one field changes one field.
	SpeciesRecipe oak = *FindBuiltInSpecies("Oak");
	const SpeciesRecipe before = oak;
	const SpeciesField *height = FindSpeciesField("Height");
	REQUIRE(height != nullptr);
	const std::string text = "{\"" + std::string(height->Group) + "\": {\"Height\": 21}}";
	REQUIRE(ReadSpecies(text, oak) == "");
	CHECK(oak.Height == 21.0f);
	CHECK(oak.Spread == before.Spread);
	CHECK(SpeciesSignature(oak) != SpeciesSignature(before));
	oak.Height = before.Height;
	CHECK(SpeciesSignature(oak) == SpeciesSignature(before));

	// Out of range is brought into it.
	const std::string giant = "{\"" + std::string(height->Group) + "\": {\"Height\": 1e30}}";
	REQUIRE(ReadSpecies(giant, oak) == "");
	CHECK(oak.Height == height->Maximum);
}

TEST_CASE("a recipe that is not one is refused whole", "[vegetation][species]") {
	const SpeciesRecipe before = *FindBuiltInSpecies("Oak");
	const std::string group(FindSpeciesField("Height")->Group);
	std::string deep;
	for (int level = 0; level < 5000; ++level)
		deep += "{\"a\":";
	const std::string hostile[] = {
		"",
		"null",
		"[]",
		"{",
		"{\"Name\": 4}",
		"{\"Name\": \"\"}",
		"{\"Name\": \"../../etc/passwd\"}",
		"{\"Name\": \"" + std::string(65, 'a') + "\"}",
		"{\"Form\": \"Triffid\"}",
		"{\"Nonsense\": 1}",
		"{\"" + group + "\": 3}",
		"{\"" + group + "\": {\"Height\": \"tall\"}}",
		"{\"" + group + "\": {\"Height\": {}}}",
		"{\"" + group + "\": {\"Heihgt\": 3}}",
		"{\"" + group + "\": {\"Height\": 4}} trailing",
		deep,
		std::string(MAXIMUM_RECIPE_BYTES + 1, ' '),
	};
	for (const std::string &text : hostile) {
		INFO(text.substr(0, 80));
		SpeciesRecipe recipe = before;
		CHECK_FALSE(ReadSpecies(text, recipe).empty());
		CHECK(recipe == before);
	}

	// Numbers that are not numbers take the default.
	SpeciesRecipe broken;
	broken.Height = std::nanf("");
	broken.LeafCount = INFINITY;
	broken.Moisture = {0.9f, 0.1f, std::nanf(""), 0.5f};
	ClampSpecies(broken);
	for (const SpeciesField &field : SpeciesFields())
		for (size_t index = 0; index < field.Width(); ++index) {
			CHECK(std::isfinite(field.Read(broken)[index]));
			if (field.Kind == SpeciesFieldKind::Band && index > 0)
				CHECK(field.Read(broken)[index] >= field.Read(broken)[index - 1]);
		}
}
