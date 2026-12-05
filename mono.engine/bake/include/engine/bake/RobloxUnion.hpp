#pragma once

// A Roblox union's baked mesh: the `MeshData` bytes of a `PartOperationAsset`,
// in Roblox's `CSGMDL` format, read into triangles.
//
// A place saved by Roblox Studio rarely holds this itself. The union keeps an
// `AssetId`, and the asset behind it (fetched with roblox-files'
// `rbxl download-unions`) is a one-instance `.rbxm` whose `MeshData` is what
// this reads. `ReadRobloxModel` reads that `.rbxm`; this reads the property.
//
// **Three versions, two layouts.**
//
// - **2 and 4** are XOR-obfuscated with a 31-byte cycle from the first byte.
//   After the obfuscation: `CSGMDL`, a `uint32` version, 32 bytes of hash, a
//   vertex count, a stride that is always 84, the vertices (position, normal,
//   RGBA colour, a face id, UV, tangent, two zeroed spans) and a `uint32`
//   index list. Version 4 adds a `uint32` list after the indices that nothing
//   here needs.
// - **5** obfuscates only its ten-byte magic. Each attribute is its own array
//   with a `uint16` count: positions, normals and tangents as three biased
//   `uint16`s, RGBA colours, one face id byte per vertex, UVs. Indices are
//   delta-coded - a byte below 64 adds itself, 64 to 127 adds itself minus
//   128, and a byte from 128 starts a three-byte big-endian 23-bit offset -
//   and a short list of markers splits them into levels of detail, of which
//   only the first (the full mesh) is returned.
//
// The layouts were reverse-engineered by the community; rbx_mesh
// (github.com/krakow10/rbx_mesh, MIT or Apache-2.0) is the reference checked
// against.
//
// **Positions are in studs, centred on the union, at its `InitialSize`.** A
// union resized in Studio scales this mesh by `Size / InitialSize`.
//
// Every count is checked against the bytes present before it is used, and an
// index past the last vertex refuses the mesh, per this module's `AGENTS.md`.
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

	// One union's mesh, one entry per vertex in each array, and three indices
	// per triangle.
	struct RobloxUnionMesh {
		// The `CSGMDL` version it was read from: 2, 4 or 5.
		uint32_t Version = 0;
		std::vector<core::Vector3> Positions;
		std::vector<core::Vector3> Normals;
		// Each vertex's colour from the union's children. Roblox draws it when
		// the union's `UsePartColor` is false.
		std::vector<core::Color3> Colours;
		std::vector<float> Alphas;
		std::vector<core::Vector2> UVs;
		std::vector<uint32_t> Indices;
	};

	// Reads `MeshData` bytes. Fails, leaving `out` untouched, on anything but
	// a complete, well-formed version 2, 4 or 5 mesh.
	bool ReadRobloxUnionMesh(std::span<const std::byte> meshData, RobloxUnionMesh &out, std::string &failure);
}
