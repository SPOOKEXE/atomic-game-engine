#pragma once

// Mesh operations over packed little-endian buffers the caller owns.
//
// Two families. The `Into` functions build the same shapes as `Mesh.hpp` into
// caller-sized buffers, in doubles and in the order of the Luau loops plugins
// fall back to, so a script gets the same bytes from either; they place rings
// and wind caps the way those loops do, which is not how `Mesh.hpp` does it.
// Positions are f64 x, y, z; indices are u32.
//
// The rest work on f32 streams: skinning, normals, smoothing and depth.
//
// Every function is deterministic and compiled with floating-point contraction
// off. Each returns false and writes nothing when a buffer is too short or an
// index is out of range.
//
// Sizes a caller allocates, where Bands(rings, sides, closed) is
// 6 * sides * (closed ? rings : rings - 1):
//   TubeInto       positions n * sides,       indices Bands(n, sides, closed)
//   LatheInto      positions rows * sides,    indices Bands(rows, sides, false)
//   CapInto        positions rings * n + 1,   indices 6 n (rings - 1) + 3 n
//   StitchInto     positions 2 * count,       indices Bands(2, count, false)
//   MirrorInto     positions 2 v,             indices 2 i
//   MergeInto      positions va + vb,         indices ia + ib
//   SubdivideInto  positions v + i,           indices 4 i
//
// @tier L1 · shared

#include <engine/core/math/MeshView.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace engine::core::math::mesh {

	// The most smoothing iterations one call runs. Native code runs outside a
	// script's step budget, so one call must not be able to run for ever; 256
	// iterations over 25k vertices is still a few milliseconds.
	inline constexpr uint32_t MAX_SMOOTH_ITERATIONS = 256;

	// The most cubes deep `Depth` marches from one vertex, for the same reason:
	// an endless `limit`, or a cube too small to advance by, refuses.
	inline constexpr double MAX_DEPTH_STEPS = 65536.0;

	// Quads between consecutive rings of `sides` vertices.
	bool BandsInto(Bytes indices, uint32_t rings, uint32_t sides, bool closed);

	bool TubeInto(
		Bytes positions,
		ConstBytes points,
		uint32_t count,
		double radius,
		double taper,
		uint32_t sides,
		bool closed
	);

	// `profile` is f64 radius, height per row.
	bool LatheInto(
		Bytes positions, ConstBytes profile, uint32_t rows, uint32_t sides, double ox, double oy, double oz
	);

	bool CapInto(
		Bytes positions,
		Bytes indices,
		ConstBytes points,
		uint32_t count,
		double height,
		uint32_t rings,
		bool flip
	);

	bool
	StitchInto(Bytes positions, ConstBytes a, uint32_t aCount, ConstBytes b, uint32_t bCount, uint32_t count);

	// Reflected across x = 0 and joined, the reflection's winding reversed.
	bool MirrorInto(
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
	int64_t SubdivideInto(
		Bytes positions,
		Bytes indices,
		ConstBytes source,
		uint32_t vertices,
		ConstBytes sourceIndices,
		uint32_t indexCount
	);

	bool MergeInto(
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

	// Linear blend skinning: `out[v] = sum_k weights[v][k] * (M[indices[v][k]] * input[v])`.
	//
	// - `input`, `out`: `count` positions, 3 f32 each.
	// - `matrices`: 3x4 row-major f32 matrices, 12 values each (`r0 r1 r2`,
	//   each row `m0 m1 m2 t`). The matrix count is the stream length / 48.
	// - `indices`: 4 u16 per vertex. `weights`: 4 f32 per vertex.
	//
	// A zero weight skips its slot; a nonzero weight naming a matrix past the
	// end refuses the call. Weights are not normalised. `out` may be `input`.
	bool Skin(
		Bytes out,
		ConstBytes input,
		ConstBytes matrices,
		ConstBytes indices,
		ConstBytes weights,
		uint32_t count
	);

	// Area-weighted vertex normals.
	//
	// - `positions`: `count` positions, 3 f32 each. `out`: `count` normals.
	// - `triangles`: u32 triples; the triangle count is the stream length / 12.
	// - `weld`: optional, one u32 per vertex naming the vertex whose normal it
	//   shares. Seam duplicates name one canonical vertex, so a UV seam does not
	//   show as a lighting crease. Every named vertex must be below `count`.
	//
	// Each triangle adds its unnormalised face cross product (twice its area,
	// so larger faces weigh more) to its three corners, summed in double, then
	// each sum is normalised. A vertex no triangle touches gets `(0, 0, 0)`.
	bool Normals(
		Bytes out, ConstBytes positions, ConstBytes triangles, std::optional<ConstBytes> weld, uint32_t count
	);

	// Masked Laplacian smoothing (Relax, and Sag cleanup).
	//
	// - `positions`, `out`: positions, 3 f32 each. The vertex count is
	//   `offsets` length / 4 - 1.
	// - `offsets`, `neighbours`: CSR adjacency in u32. Vertex `v`'s neighbours
	//   are `neighbours[offsets[v] .. offsets[v + 1]]`. Offsets must not
	//   decrease and every neighbour must be a vertex.
	// - `mask`: optional, one f32 per vertex scaling `amount` there. Absent
	//   means 1 everywhere; 0 pins a vertex.
	//
	// Each iteration moves every vertex `amount * mask` of the way to the mean
	// of its neighbours, reading only the previous iteration (Jacobi), so the
	// result does not depend on vertex order. `out` may be `positions`.
	bool Smooth(
		Bytes out,
		ConstBytes positions,
		ConstBytes offsets,
		ConstBytes neighbours,
		std::optional<ConstBytes> mask,
		uint32_t iterations,
		float amount
	);

	// How deep the mesh is under each vertex: a ray from each vertex inward
	// (against its normal), started `inset` inside, marched through a hash of
	// `cell`-sized cubes in steps of half a cell, and stopped at the nearest
	// Moller-Trumbore hit on a triangle that does not use the vertex. The
	// march begins `starts[v]` along the ray; a start at `limit` (as f32)
	// skips it.
	// Writes f32 depth + inset per vertex, `limit` + inset where nothing is
	// hit. Refuses when `limit` is more than `MAX_DEPTH_STEPS` cubes away or the
	// triangles touch over two million cubes. Everything runs in doubles in the
	// order of the equivalent Luau.
	//   positions, normals  f32 x, y, z per vertex
	//   triangles           u32 a, b, c per triangle
	//   starts              f32 per vertex
	bool Depth(
		Bytes out,
		ConstBytes positions,
		ConstBytes normals,
		ConstBytes triangles,
		uint32_t triangleCount,
		uint32_t vertexCount,
		ConstBytes starts,
		double limit,
		double cell,
		double inset
	);
}

namespace engine::core::math::triangles {

	// The point nearest (x, y, z) on a list of triangles and the value the
	// nearest one carries: each triangle `stride` f64 (at least 10), its
	// corners a, b, c then the value. A triangle whose first corner is more
	// than `reach` farther than the best so far is skipped unvisited (every
	// triangle must fit within `reach` of its first corner). Ties keep the
	// earlier triangle; no triangle answers the point itself and 0.
	std::optional<std::array<double, 4>> NearestInRows(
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
	std::optional<std::vector<double>> Facing(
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
