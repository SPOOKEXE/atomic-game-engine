// A species recipe is text somebody else may have written: it comes out of game
// files, scripts and the clipboard. Whatever it says, it is refused whole or it
// becomes a recipe with every number in its range that is written and read back
// unchanged.

#include <engine/vegetation/Species.hpp>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace {
	void Require(bool condition) {
		if (!condition) std::abort();
	}
}

extern "C" int LLVMFuzzerInitialize(int *count, char ***arguments) {
	if (*count != 3 || std::string_view((*arguments)[1]) != "--write-seeds") return 0;
	const std::filesystem::path directory((*arguments)[2]);
	std::filesystem::create_directories(directory);
	for (const engine::vegetation::SpeciesRecipe &recipe : engine::vegetation::BuiltInSpecies()) {
		std::ofstream file(directory / (recipe.Name + ".json"), std::ios::binary);
		file << engine::vegetation::WriteSpecies(recipe);
		file.close();
		Require(file.good());
	}
	std::exit(0);
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	using namespace engine::vegetation;
	const std::string_view text(reinterpret_cast<const char *>(data), size);
	SpeciesRecipe recipe;
	recipe.Name = "untouched";
	if (const std::string problem = ReadSpecies(text, recipe); !problem.empty()) {
		// Refused whole: nothing of it was taken.
		Require(recipe.Name == "untouched");
		return 0;
	}
	for (const SpeciesField &field : SpeciesFields())
		for (size_t index = 0; index < field.Width(); ++index) {
			const float value = field.Slot(recipe)[index];
			Require(std::isfinite(value) && value >= field.Minimum && value <= field.Maximum);
		}
	const std::string written = WriteSpecies(recipe);
	SpeciesRecipe again;
	Require(ReadSpecies(written, again).empty());
	Require(WriteSpecies(again) == written);
	return 0;
}
