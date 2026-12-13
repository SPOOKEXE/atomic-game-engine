#pragma once

// Reads a resident mesh as the geometry rays trace, whatever its vertex format,
// and poses one on the CPU as `instance.glsl` poses it on the device.

#include <engine/assets/Mesh.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/render/raytrace/GeometryScene.hpp>
#include <engine/render/resources/MeshTable.hpp>

#include <span>
#include <vector>

namespace engine::render {
	// A resident mesh's corners, triangles and material runs. False when it has
	// no host copy or no triangles.
	bool ReadMesh(const MeshTable &table, const MeshEntry &entry, GeometryMesh &out);

	// Each vertex moved by its joints' weights. A vertex without weights stays.
	void SkinMesh(
		std::span<const assets::MeshVertex> vertices,
		std::span<const core::CFrame> joints,
		std::vector<glm::vec3> &positions,
		std::vector<glm::vec3> &normals
	);
}
