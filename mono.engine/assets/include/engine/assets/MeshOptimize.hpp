#pragma once

// Puts a mesh in the order a GPU draws it fastest.
//
// Three orders, one after another: triangles so that a corner is transformed once
// and reused, groups of triangles so that the outside of a shape is drawn before
// what it hides, and vertices in the order the triangles ask for them. None of
// them changes a triangle, and the winding and the material runs stay.
//
// @tier L8 · shared

#include <engine/assets/Mesh.hpp>

#include <cstddef>
#include <cstdint>
#include <span>

namespace engine::assets {

	// The size of the transformed-vertex cache the orders aim at. Smaller than any
	// current device keeps, so an order good here is good on all of them.
	inline constexpr uint32_t VERTEX_CACHE_ENTRIES = 16;

	// How many vertices a device transforms for each triangle, through a cache of
	// `entries` that drops the oldest. Three is no reuse, and a large grid cannot
	// go below one half.
	//
	// @param indices     A triangle list.
	// @param vertexCount How many vertices it indexes.
	float VertexCacheMissRatio(
		std::span<const uint32_t> indices, size_t vertexCount, uint32_t entries = VERTEX_CACHE_ENTRIES
	);

	// Reorders a mesh in place.
	//
	// Runs keep their place and their triangles. A vertex no triangle uses is
	// dropped, and morph targets and shader attributes follow the vertices they
	// belong to. The same mesh gives the same result.
	//
	// @return `false`, changing nothing, for an invalid mesh.
	bool OptimizeMesh(MeshData &mesh);
}
