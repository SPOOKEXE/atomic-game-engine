#pragma once

// Grown plants as `EditableMesh` geometry, and placed ones as foliage instances.
//
// Per vertex, two channels say what a shader needs:
//   Attribute0: linear red, green, blue, and how much sky reaches the vertex.
//   Attribute1: lean in metres, shake in metres, phase 0 to 1, and the tissue:
//               1 leaf, 2 petal, and wood by how banded its bark is, 0 to 0.9,
//               with -0.5 for the ringed stem of a palm and -1 for a skin that is
//               no bark.
// `Colours` stays white, as the first channel holds the colour.

#include <engine/core/types/CFrame.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/foliage/FoliageField.hpp>
#include <engine/vegetation/Placement.hpp>

#include <array>
#include <span>
#include <vector>

namespace engine::vegetation {

	// A mesh for a part, which is scaled to fit a box: its middle is the origin.
	struct FittedMesh {
		scene::PreparedEditableMesh Prepared;
		// Where the box's middle was before centring.
		core::Vector3 Centre;
		core::Vector3 HalfExtent;
	};

	// Every level of an individual, for a part whose shader is
	// `engine.Vegetation`. All levels share one box, because a part has one size
	// whichever of them is drawn.
	std::array<FittedMesh, PLANT_LEVELS> MeshesOfPlant(const SpeciesRecipe &recipe, const Plant &plant);

	// A foliage instance's tint and wind weight stop at one. A plant may be this
	// much brighter than its species, and its wind this much harder than the
	// species', because the mesh holds that much more and the instance less.
	inline constexpr float TINT_ROOM = 2.0f;
	inline constexpr float WIND_ROOM = 4.0f;

	// An individual a foliage field can draw.
	struct FoliageMeshes {
		// The root is the origin.
		std::array<scene::PreparedEditableMesh, PLANT_LEVELS> Levels;
		std::array<uint32_t, PLANT_LEVELS> Triangles{};
		size_t Bytes = 0;
		// The longest side of its box.
		float Size = 0.0f;
		// Metres its top leans and its leaves shake, `WIND_ROOM` and all.
		float Lean = 0.0f;
		float Shake = 0.0f;
		// How far a character pushes it over, 0 to 1.
		float Bend = 0.0f;
		float Translucency = 0.0f;
		bool Ground = false;
	};
	FoliageMeshes FoliageMeshesOf(const SpeciesRecipe &recipe, const Plant &plant);

	// The plants of one individual, packed. `Slot` is
	// `species * PLANT_VARIANTS + variant`.
	struct PackedPlants {
		uint16_t Slot = 0;
		std::vector<scene::FoliageInstance> Plants;
	};

	// Sorts plants by individual and packs them, in slot order and keeping theirs
	// within one. The wind weight is for a layer's `Wind` of one.
	//
	// @param frame Where the field they go to stands, unturned.
	std::vector<PackedPlants> PackPlants(std::span<const PlantInstance> plants, const core::Vector3 &frame);

	// Host bytes of a mesh's arrays.
	size_t BytesOf(const scene::EditableMeshGeometry &geometry);

	// The turn that stands a plant on its ground.
	core::CFrame FrameOf(const PlantInstance &plant);

	// Where the cylinder of `trunk` lies, for a plant that stands at `plant`.
	core::CFrame TrunkFrame(const core::CFrame &plant, const Trunk &trunk);
}
