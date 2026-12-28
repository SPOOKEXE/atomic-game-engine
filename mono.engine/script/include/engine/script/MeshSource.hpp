#pragma once

// What a world knows of a mesh that arrived: the readable copy that
// `ContentService:ReadMesh` hands to scripts, and what `scene::MeshCatalogue` keeps.
// Gathered once per arriving mesh by whatever decoded it, and recorded in every world.
//
// @tier L9 · shared

#include <engine/assets/Mesh.hpp>
#include <engine/scene/content/MeshCatalogue.hpp>

#include <cstdint>
#include <memory>
#include <vector>

namespace engine::script {
	// Packs a mesh's vertices, indices, material runs and skeleton.
	//
	// @param mesh A mesh `assets::Mesh::Read` accepted.
	// @return The shared readable copy.
	// @since v0.26
	std::shared_ptr<const scene::MeshSource> BuildMeshSource(const assets::MeshData &mesh);

	// What scripts and the properties panel can ask of a mesh without the renderer.
	struct MeshFacts {
		uint32_t Triangles = 0;
		// The textures its submeshes name, in submesh order and with repeats: which run
		// wears which is a fact.
		std::vector<core::Name> Sheets;
		scene::MeshSkinning Skinning;
		core::Vector3 Size;
		// Shared by every world.
		std::shared_ptr<const scene::MeshSource> Source;
	};

	// @param mesh A mesh `assets::Mesh::Read` accepted.
	MeshFacts MeshFactsOf(const assets::MeshData &mesh);

	// Gives a world the facts of the mesh `name`. Call it for each open world when the
	// mesh arrives, and for a world that opens later.
	void RecordMeshFacts(ecs::Store &store, const core::Name &name, const MeshFacts &facts);
}
