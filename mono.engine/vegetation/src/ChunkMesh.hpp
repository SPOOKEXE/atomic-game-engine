#pragma once

// Plants as `EditableMesh` geometry.
//
// Per vertex, the channels `engine.Vegetation.glsl` reads:
//   Attribute0: linear red, green, blue, and how much sky reaches the vertex.
//   Attribute1: sway in metres at a breeze, flutter in metres, phase 0 to 1, and
//               the tissue: 0 wood, 1 leaf, 2 petal. Bark adds its banding, 0 to
//               0.9, to the tissue.
// `Colours` stays white: the renderer cuts a mesh into one draw per vertex colour.

#include <engine/core/types/CFrame.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/vegetation/Layer.hpp>
#include <engine/vegetation/Placement.hpp>

#include <span>

namespace engine::vegetation {

	class PlantCache;

	// The box a mesh is fitted by, with its middle at the mesh's origin.
	struct FittedMesh {
		scene::PreparedEditableMesh Prepared;
		// Where the box's middle was before centring.
		core::Vector3 Centre;
		core::Vector3 HalfExtent;
	};

	// Every level of an individual, untinted: the part that draws it carries the
	// tint. All levels share one box, because a part has one size whichever of
	// them is drawn.
	std::array<FittedMesh, PLANT_LEVELS> MeshesOfPlant(const SpeciesRecipe &recipe, const Plant &plant);

	// How the ground cover of a tile is thinned at each level: the share of the
	// plants kept, spread wider to cover the same ground.
	inline constexpr std::array<float, PLANT_LEVELS> GROUND_SHARE{1.0f, 0.85f, 0.55f, 0.34f};

	// Tiles of a chunk, and which of them a position belongs to. A plant sunk a
	// little over the chunk's edge still belongs to the tile beside it.
	inline constexpr size_t CHUNK_TILES = 4;
	size_t TileOf(const core::Vector3 &position, const core::Vector2 &chunk);

	// Merges the ground cover that stands on one tile.
	//
	// @param cleared Plants whose root is in one of these are left out.
	// @param chunk   The low corner of the chunk the plants were placed in.
	FittedMesh MeshOfGround(
		const PlantCache &cache,
		std::span<const PlantInstance> plants,
		std::span<const VegetationClearing> cleared,
		const core::Vector2 &chunk,
		size_t tile,
		size_t level
	);

	// Host bytes of a mesh's arrays.
	size_t BytesOf(const scene::EditableMeshGeometry &geometry);

	// The turn that stands a plant on its ground.
	core::CFrame FrameOf(const PlantInstance &plant);
}
