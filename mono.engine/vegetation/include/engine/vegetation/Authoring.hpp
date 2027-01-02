#pragma once

// One plant as ordinary instances, for a script or an editor that wants to place
// a tree by hand.
//
// What these make is authored content like any other: it is saved and sent with
// its meshes, which for a tree is megabytes. A wood is a `VegetationLayer`.
//
// @tier L8 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/vegetation/Species.hpp>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace engine::ecs {
	class Store;
}

namespace engine::vegetation {

	// The stock surface shader plants wear, and the grey a part has when its leaves
	// keep the colour they were grown. A part's colour stops at one and a plant may
	// be brighter than its species, so the shader doubles it.
	//@{
	inline constexpr std::string_view PLANT_SHADER = "engine.Vegetation";
	inline constexpr float PLANT_TINT = 0.5f;
	//@}

	// Which individual to make.
	struct PlantOptions {
		uint64_t Seed = 1;
		// 0 is a seedling and 1 is full grown.
		float Age = 1.0f;
		// 0 spring, 0.25 summer, 0.5 autumn, 0.75 winter.
		float Season = 0.25f;
		// Where its root is and which way is up.
		core::CFrame Frame;
		// Whether a woody plant gets a solid stem.
		bool Collide = true;
		// Whether it is one player's alone, made by a script on that player's side.
		bool PlayersOwn = false;
	};

	// Grows a plant as a `Model`: a `MeshPart` holding its four `EditableMesh`
	// levels and a `Material`, and an invisible `Part` for the stem. The caller
	// gives it a parent.
	//
	// Grows on the calling thread, tens of milliseconds for a big tree.
	//
	// @param recipe A recipe `ClampSpecies` has passed.
	// @return Null when the world makes no instances.
	ecs::Entity MakePlant(ecs::Store &store, const SpeciesRecipe &recipe, const PlantOptions &options);

	// One level of a plant as geometry, with its root at the origin.
	struct GrownMesh {
		scene::PreparedEditableMesh Mesh;
		core::Vector3 Minimum;
		core::Vector3 Maximum;
	};

	// Grows one level of a plant. `Frame` and `Collide` of the options are not read.
	//
	// @threadsafe
	GrownMesh GrowPlantMesh(const SpeciesRecipe &recipe, const PlantOptions &options, size_t level);

	// Grows one level of a plant as an `EditableMesh` with its root at the origin.
	ecs::Entity MakePlantMesh(
		ecs::Store &store, const SpeciesRecipe &recipe, const PlantOptions &options, size_t level = 0
	);
}
