#include "PlantCache.hpp"

namespace engine::vegetation {

	PlantCache::PlantCache(std::vector<SpeciesRecipe> species, uint64_t seed, float season)
		: Recipes(std::move(species)), Seed(seed), Season(season),
		  Entries(std::make_unique<Entry[]>(Recipes.size() * PLANT_VARIANTS)) {}

	const Plant &PlantCache::Get(uint16_t species, uint8_t variant) const {
		Entry &entry = Entries[size_t{species} * PLANT_VARIANTS + variant];
		std::call_once(entry.Once, [&] {
			const SpeciesRecipe &recipe = Recipes[species];
			entry.Individual = GrowPlant(recipe, VariantRequest(recipe, Seed, variant, Season));
			Grown.fetch_add(entry.Individual.Bytes(), std::memory_order_relaxed);
		});
		return entry.Individual;
	}
}
