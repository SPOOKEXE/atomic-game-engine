#pragma once

// Triangle math and a triangle tree: closest points, ray hits and a
// buffer-packed BVH. The `Triangle` script global and `MeshTracker` use it.
//
// The plain functions answer one triangle at a time: the closest point as
// barycentric weights (Ericson, Real-Time Collision Detection 5.1.5), a ray hit
// (Moller-Trumbore), the normal, the area, and a point from weights.
//
// A tree is a bounding volume hierarchy over packed vertex streams, built into
// one self-contained byte string so a script can keep it as a `buffer` (Luau)
// or `ArrayBuffer` (JavaScript) with no object lifetime of its own. It copies
// the triangle corners, so later edits to the positions need a rebuild.
//
// Streams are little-endian: positions are f32 x, y, z per vertex, triangles
// are u32 i, j, k per triangle.
//
// `scriptluau/LuauGeometry.cpp` and `scriptjs/JsGeometry.cpp` only turn
// arguments into these calls.
//
// @tier L1 · shared

#include <engine/core/types/Vector3.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace engine::core::geometry {

	using ConstBytes = std::span<const std::byte>;

	// Weights of a triangle's three corners; they sum to one.
	struct Barycentric {
		float A = 1.0f;
		float B = 0.0f;
		float C = 0.0f;
	};

	// The weights of the point on triangle abc closest to p.
	Barycentric ClosestBarycentric(
		const core::Vector3 &p, const core::Vector3 &a, const core::Vector3 &b, const core::Vector3 &c
	);

	// The point at weights w on triangle abc.
	core::Vector3
	Evaluate(const core::Vector3 &a, const core::Vector3 &b, const core::Vector3 &c, const Barycentric &w);

	// The unit normal of abc by the right-hand rule (counter-clockwise faces
	// the viewer), or zero for a degenerate triangle.
	core::Vector3 Normal(const core::Vector3 &a, const core::Vector3 &b, const core::Vector3 &c);

	float Area(const core::Vector3 &a, const core::Vector3 &b, const core::Vector3 &c);

	// Where a ray met one triangle: its distance along the ray and the weights there.
	struct RayHit {
		float Distance = 0.0f;
		Barycentric Weights;
	};

	// Where the ray from `origin` along `direction` meets abc, measured in
	// multiples of `direction`, if it does so at a positive distance no further
	// than `limit`. A one-sided cast skips back faces (the normal pointing
	// along the ray).
	std::optional<RayHit> Raycast(
		const core::Vector3 &origin,
		const core::Vector3 &direction,
		const core::Vector3 &a,
		const core::Vector3 &b,
		const core::Vector3 &c,
		float limit,
		bool twoSided
	);

	// A tree over `triangleCount` triangles, or nullopt when a stream is too
	// short or an index names no vertex.
	std::optional<std::vector<std::byte>>
	BuildTree(ConstBytes positions, ConstBytes triangles, uint32_t triangleCount);

	// Whether `tree` has the shape `BuildTree` writes. Every query checks.
	bool IsTree(ConstBytes tree);

	uint32_t TreeTriangleCount(ConstBytes tree);

	// The triangle a ray met in a tree, its distance, weights and the point hit.
	struct TreeHit {
		uint32_t Triangle = 0;
		float Distance = 0.0f;
		Barycentric Weights;
		core::Vector3 Position;
	};

	// The nearest triangle the ray meets in `tree`, see `Raycast`.
	std::optional<TreeHit> CastTree(
		ConstBytes tree,
		const core::Vector3 &origin,
		const core::Vector3 &direction,
		float limit,
		bool twoSided
	);

	// Every triangle the ray meets in `tree`, nearest first.
	std::vector<TreeHit> CastTreeAll(
		ConstBytes tree,
		const core::Vector3 &origin,
		const core::Vector3 &direction,
		float limit,
		bool twoSided
	);

	// The point on the surface in `tree` closest to `point`, no further than
	// `limit`. `Distance` is the straight-line distance to it.
	std::optional<TreeHit> NearestInTree(ConstBytes tree, const core::Vector3 &point, float limit);
}
