#pragma once

// What `MeshTable::Add` reads out of a mesh beside its bytes.
//
// All of it is a pure function of the mesh and costs more than the copy into the
// table, so a worker makes it ahead and the frame thread only installs it.
//
// @tier L12 · client

#include <engine/assets/Mesh.hpp>
#include <engine/core/Name.hpp>
#include <engine/render/resources/MeshTable.hpp>

#include <cstdint>
#include <vector>

namespace engine::render {
	class Renderer;

	// Made by `DeriveMesh` and good for exactly the mesh it was made from.
	struct MeshDerived {
		// Whether the mesh may enter the table at all.
		bool Valid = false;
		// Which shader channels the mesh carries, and their values vertex by vertex.
		uint8_t AttributeMask = 0;
		std::vector<float> Attributes;
		// The key under which equal meshes find each other. Never zero for a valid one.
		uint64_t Content = 0;
		// As in `MeshEntry`. The ranges count from the start of the mesh.
		std::vector<MeshCluster> Clusters;
		float UvDensity = 0.0f;
		std::vector<float> RunUvDensity;
	};

	// Reads no shared state, so any thread may call it.
	MeshDerived DeriveMesh(const assets::MeshData &mesh);

	// `Renderer::AddMesh` for a mesh whose derived part is made already, with the
	// same result.
	bool AddDerivedMesh(
		Renderer &renderer,
		const core::Name &name,
		const assets::MeshData &mesh,
		const MeshDerived &derived,
		core::Name owner = {}
	);
}
