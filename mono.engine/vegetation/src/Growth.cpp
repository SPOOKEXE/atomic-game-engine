#include "PlantBuilder.hpp"
#include "Trunks.hpp"

#include <engine/core/Profiling.hpp>

#include <algorithm>
#include <cmath>

namespace engine::vegetation {

	size_t Plant::Bytes() const {
		size_t bytes = sizeof(Plant);
		for (const PlantMesh &mesh : Levels)
			bytes +=
				mesh.Vertices.capacity() * sizeof(PlantVertex) + mesh.Indices.capacity() * sizeof(uint32_t);
		return bytes;
	}

	float AgeScale(float age) {
		// Fast at first, slow near full height.
		const float left = 1.0f - age;
		return 1.0f - 0.82f * left * left;
	}

	float AgeRadiusScale(float age) {
		// Stems go on thickening after they stop rising.
		return 0.12f + 0.88f * age * age;
	}

	Plant GrowPlant(const SpeciesRecipe &species, const GrowthRequest &requested) {
		ENGINE_PROFILE("Vegetation::GrowPlant");
		const SpeciesRecipe recipe =
			species.CrownVariation > 0.0f ? IndividualOf(species, requested.Seed) : species;
		GrowthRequest request = requested;
		request.Age = std::clamp(request.Age, 0.0f, 1.0f);
		request.Leaves = std::clamp(request.Leaves, 0.0f, 1.0f);
		Plant plant;
		switch (recipe.Form) {
		case PlantForm::Tree:
		case PlantForm::Shrub:
			GrowBranched(recipe, request, plant);
			break;
		case PlantForm::Palm:
		case PlantForm::Fern:
			GrowFronds(recipe, request, plant);
			break;
		case PlantForm::Grass:
			GrowBlades(recipe, request, plant);
			break;
		case PlantForm::Flower:
			GrowFlowers(recipe, request, plant);
			break;
		case PlantForm::Moss:
			GrowMoss(recipe, request, plant);
			break;
		case PlantForm::Cactus:
			GrowCactus(recipe, request, plant);
			break;
		case PlantForm::Mushroom:
			GrowMushrooms(recipe, request, plant);
			break;
		case PlantForm::Log:
			GrowLog(recipe, request, plant);
			break;
		case PlantForm::Litter:
			GrowLitter(recipe, request, plant);
			break;
		}
		bool first = true;
		for (const PlantMesh &mesh : plant.Levels) {
			for (const PlantVertex &vertex : mesh.Vertices) {
				plant.Minimum = first ? vertex.Position : plant.Minimum.Min(vertex.Position);
				plant.Maximum = first ? vertex.Position : plant.Maximum.Max(vertex.Position);
				first = false;
			}
		}
		return plant;
	}
}
