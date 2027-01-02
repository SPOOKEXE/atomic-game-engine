#pragma once

// Reads a resident mesh as the geometry rays trace, whatever its vertex format,
// and poses one on the CPU as `instance.glsl` poses it on the device.

#include "raytrace/GeometryScene.hpp"

#include <engine/assets/Mesh.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/render/resources/MeshTable.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace engine::render {
	// A resident mesh's corners, triangles and material runs. False when it has
	// no host copy or no triangles.
	bool ReadMesh(const MeshTable &table, const MeshEntry &entry, GeometryMesh &out);

	// Makes the sprays of a plant's mesh leaves that cover as much, for what reads its triangles
	// and not the holes `foliage-spray.glsl` cuts into them.
	//
	// @param mesh What `ReadMesh` gave for `entry`.
	void NarrowSprays(const MeshTable &table, const MeshEntry &entry, GeometryMesh &mesh);

	// Merges the corners that share a cell of a grid over the mesh, `cells` along its
	// longest side, and drops the triangles that leaves with no area. The surface
	// moves by less than a cell, runs and texture coordinates stay, and sides that
	// face different ways keep their own normals.
	void CoarsenMesh(GeometryMesh &mesh, uint32_t cells);

	// Each vertex moved by its joints' weights. A vertex without weights stays.
	void SkinMesh(
		std::span<const assets::MeshVertex> vertices,
		std::span<const core::CFrame> joints,
		std::vector<glm::vec3> &positions,
		std::vector<glm::vec3> &normals
	);
}
