#pragma once

// Roblox's mesh files: what a MeshPart's `MeshId` or `MeshContent` names, read
// into triangles. Also the result type a union's baked mesh is read into
// (`RobloxUnion.hpp`), since the two are drawn the same way.
//
// A place stores only the asset id; the file comes from roblox-files'
// `rbxl download-assets`, which saves each as `<asset id>.mesh`.
//
// **Versions read:**
//
// - **1.00 and 1.01** are text: a version line, a face count, then one line of
//   `[x,y,z][nx,ny,nz][u,v,w]` triples, three per face. 1.00 positions are
//   twice the size they mean and are halved; the V coordinate is flipped.
// - **2.00, 3.00 and 3.01**: a binary header naming its own size, a vertex
//   size of 36 or 40 bytes (position, normal, UV, tangent, and an RGBA colour
//   in the 40-byte form), `uint32` triangles, and from 3.00 a list of level of
//   detail boundaries.
// - **4.00, 4.01 and 5.00** add bones, skin weights, subsets and (5.00) facial
//   animation after the triangles. Those are skipped: the mesh is drawn in its
//   rest pose.
//
// Only the first level of detail, the full mesh, is returned. Versions 6 and 7
// split the file into named, optionally compressed chunks and are refused by
// version rather than misread.
//
// The binary layouts follow rbx_mesh (github.com/krakow10/rbx_mesh, MIT or
// Apache-2.0). Every count is checked against the bytes present before it is
// used, and an index past the last vertex refuses the mesh, per this
// module's `AGENTS.md`.
//
// @tier L9 · shared

#include <engine/core/types/Color3.hpp>
#include <engine/core/types/Vector2.hpp>
#include <engine/core/types/Vector3.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace engine::bake {

	// One mesh, one entry per vertex in each array, and three indices per
	// triangle. Positions are in studs in the mesh's own frame; a part draws
	// the mesh fitted to its Size.
	struct RobloxMesh {
		// The version it was read from: a mesh file's version times 100
		// (100, 101, 200, 300, 301, 400, 401, 500), or a union's CSGMDL
		// version (2, 4 or 5).
		uint32_t Version = 0;
		std::vector<core::Vector3> Positions;
		std::vector<core::Vector3> Normals;
		// Each vertex's colour, white where the file has none.
		std::vector<core::Color3> Colours;
		std::vector<float> Alphas;
		std::vector<core::Vector2> UVs;
		std::vector<uint32_t> Indices;
	};

	// Reads a Roblox `.mesh` file. Fails, leaving `out` untouched, on anything
	// but a complete, well-formed mesh in a version listed above.
	bool ReadRobloxMesh(std::span<const std::byte> bytes, RobloxMesh &out, std::string &failure);
}
