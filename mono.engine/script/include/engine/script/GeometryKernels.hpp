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

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace engine::script::geometry_kernels {

	using Bytes = std::span<std::byte>;
	using ConstBytes = std::span<const std::byte>;

	// Quads between consecutive rings of `sides` vertices.
	bool Bands(Bytes indices, uint32_t rings, uint32_t sides, bool closed);

	bool Tube(
		Bytes positions,
		ConstBytes points,
		uint32_t count,
		double radius,
		double taper,
		uint32_t sides,
		bool closed
	);

	// `profile` is f64 radius, height per row.
	bool Lathe(
		Bytes positions, ConstBytes profile, uint32_t rows, uint32_t sides, double ox, double oy, double oz
	);

	bool
	Cap(Bytes positions,
		Bytes indices,
		ConstBytes points,
		uint32_t count,
		double height,
		uint32_t rings,
		bool flip);

	bool
	Stitch(Bytes positions, ConstBytes a, uint32_t aCount, ConstBytes b, uint32_t bCount, uint32_t count);

	// Reflected across x = 0 and joined, the reflection's winding reversed.
	bool Mirror(
		Bytes positions,
		Bytes indices,
		ConstBytes source,
		uint32_t vertices,
		ConstBytes sourceIndices,
		uint32_t indexCount
	);

	// One level of four-way splitting, midpoints numbered in the order edges
	// are first met. `positions` holds at least vertices + 3 * triangles and
	// `indices` 12 * triangles. Returns the vertex count written, or -1.
	int64_t Subdivide(
		Bytes positions,
		Bytes indices,
		ConstBytes source,
		uint32_t vertices,
		ConstBytes sourceIndices,
		uint32_t indexCount
	);

	bool Merge(
		Bytes positions,
		Bytes indices,
		ConstBytes a,
		uint32_t aVertices,
		ConstBytes aIndices,
		uint32_t aIndexCount,
		ConstBytes b,
		uint32_t bVertices,
		ConstBytes bIndices,
		uint32_t bIndexCount
	);

	// The point nearest (x, y, z) on a list of triangles and the value the
	// nearest one carries: each triangle `stride` f64 (at least 10), its
	// corners a, b, c then the value. A triangle whose first corner is more
	// than `reach` farther than the best so far is skipped unvisited (every
	// triangle must fit within `reach` of its first corner). Ties keep the
	// earlier triangle; no triangle answers the point itself and 0.
	std::optional<std::array<double, 4>> NearestOnTriangles(
		ConstBytes triangles, uint32_t count, uint32_t stride, double x, double y, double z, double reach
	);

	// Where a mesh's streams sit inside one buffer, by byte offset.
	struct GroupedMesh {
		// f32 x, y, z per vertex
		uint32_t Positions = 0;
		// u32 a, b, c per triangle
		uint32_t Triangles = 0;
		uint32_t TriangleCount = 0;
		// u8 group per vertex
		uint32_t Groups = 0;
	};

	// The triangles whose first corner's group is selected (`selected[group]`
	// nonzero) and whose normal (b - a) x (c - a) leans toward (ox, oy, oz) by
	// more than `threshold` (the cosine), in triangle order: 11 f64 each,
	// corners a, b, c, `values[a]` (f64 per vertex) and half the normal's
	// length (the area). Nullopt when a stream is short.
	std::optional<std::vector<double>> FacingTriangles(
		ConstBytes mesh,
		const GroupedMesh &streams,
		ConstBytes selected,
		ConstBytes values,
		double ox,
		double oy,
		double oz,
		double threshold
	);
}
