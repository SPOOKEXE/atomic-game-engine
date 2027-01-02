#pragma once

// The quantised geometry of a packed mesh file.
//
// Positions are 16 bits an axis inside the mesh's own box, normals two 16-bit
// numbers on an octahedron, texture coordinates 16 bits inside their box when the
// box is small. Each number is stored as its difference from the vertex before
// and the bytes of one kind sit together, which is what lets the Zstandard frame
// that carries a chunk find the pattern. Indices are differences from the highest
// one so far, in as few bytes as they need.
//
// Private to `Mesh.cpp`. Everything read is checked against the bytes present
// before it is allocated.

#include <engine/assets/Mesh.hpp>
#include <engine/core/Bytes.hpp>

#include <cstdint>

namespace engine::assets::detail {

	// Writes `data.Vertices` and `data.Indices`. The mesh must be valid.
	void PackGeometry(core::ByteWriter &writer, const MeshData &data);

	// Reads them back. The counts have been checked against the ceilings, and
	// nothing else has.
	bool UnpackGeometry(core::ByteReader &reader, uint32_t vertexCount, uint32_t indexCount, MeshData &out);
}
