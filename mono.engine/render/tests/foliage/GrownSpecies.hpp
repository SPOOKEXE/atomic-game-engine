#pragma once

// Meshes of the species the engine grows, for tests that need a real plant.

#include <engine/assets/Mesh.hpp>
#include <engine/vegetation/Authoring.hpp>
#include <engine/vegetation/Species.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>

namespace engine::render::test {
	// One level of a built-in species, 0 the finest. A seed gives the same plant every
	// time.
	inline assets::MeshData GrownSpecies(const char *species, size_t level = 0, uint64_t seed = 3) {
		const vegetation::SpeciesRecipe *const recipe = vegetation::FindBuiltInSpecies(species);
		REQUIRE(recipe != nullptr);
		const scene::SharedMeshGeometry grown =
			vegetation::GrowPlantMesh(*recipe, {.Seed = seed, .Frame = {}}, level).Mesh.Geometry;
		assets::MeshData mesh;
		for (size_t at = 0; at < grown.Positions.size(); ++at) {
			const core::Vector3 &point = grown.Positions[at], &normal = grown.Normals[at];
			mesh.Vertices.push_back({{point.X, point.Y, point.Z}, {normal.X, normal.Y, normal.Z}, {}});
			for (const size_t channel : {0, 1})
				mesh.Attributes[channel].push_back(grown.Attributes[channel][at]);
		}
		mesh.Indices.assign(grown.Indices.begin(), grown.Indices.end());
		mesh.ComputeBounds();
		return mesh;
	}
}
