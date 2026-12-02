#pragma once

// Geometry-node kernels over packed little-endian buffers, for the
// `GeometryKernels` script global: tube, lathe, cap, stitch, mirror and merge,
// written to the same arithmetic in the same order as the character creator
// plugin's Luau nodes, in doubles, so a script with a Luau fallback gets the
// same vertices from either. Positions are f64 x, y, z; indices are u32.
// Each returns false and writes nothing when a buffer is too short.
//
// Sizes a caller allocates:
//   Tube    positions n * sides,       indices Bands(n, sides, closed)
//   Lathe   positions rows * sides,    indices Bands(rows, sides, false)
//   Cap     positions rings * n + 1,   indices 6 n (rings - 1) + 3 n
//   Stitch  positions 2 * count,       indices Bands(2, count, false)
//   Mirror  positions 2 v,             indices 2 t
//   Merge   positions va + vb,         indices ta + tb
// where Bands(rings, sides, closed) = 6 * sides * (closed ? rings : rings - 1).
//
// @tier L9 · shared

#include <cstddef>
#include <cstdint>
#include <span>

namespace engine::script::geometry_kernels {

	using Bytes = std::span<std::byte>;
	using ConstBytes = std::span<const std::byte>;

	// Quads between consecutive rings of `sides` vertices.
	bool Bands(Bytes indices, uint32_t rings, uint32_t sides, bool closed);

	bool Tube(Bytes positions, ConstBytes points, uint32_t count, double radius, double taper, uint32_t sides, bool closed);

	// `profile` is f64 radius, height per row.
	bool Lathe(Bytes positions, ConstBytes profile, uint32_t rows, uint32_t sides, double ox, double oy, double oz);

	bool Cap(Bytes positions, Bytes indices, ConstBytes points, uint32_t count, double height, uint32_t rings, bool flip);

	bool Stitch(Bytes positions, ConstBytes a, uint32_t aCount, ConstBytes b, uint32_t bCount, uint32_t count);

	// Reflected across x = 0 and joined, the reflection's winding reversed.
	bool Mirror(Bytes positions, Bytes indices, ConstBytes source, uint32_t vertices, ConstBytes sourceIndices, uint32_t indexCount);

	// One level of four-way splitting, midpoints numbered in the order edges
	// are first met. `positions` holds at least vertices + 3 * triangles and
	// `indices` 12 * triangles. Returns the vertex count written, or -1.
	int64_t Subdivide(Bytes positions, Bytes indices, ConstBytes source, uint32_t vertices, ConstBytes sourceIndices, uint32_t indexCount);

	bool Merge(
		Bytes positions, Bytes indices, ConstBytes a, uint32_t aVertices, ConstBytes aIndices, uint32_t aIndexCount,
		ConstBytes b, uint32_t bVertices, ConstBytes bIndices, uint32_t bIndexCount
	);
}
