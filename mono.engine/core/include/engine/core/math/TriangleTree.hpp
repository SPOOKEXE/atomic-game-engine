#pragma once

// A bounding volume hierarchy over a triangle mesh, in one self-contained byte
// string, so a script can keep it as a `buffer` (Luau) or `ArrayBuffer`
// (JavaScript) with no object lifetime of its own. It copies the triangle
// corners, so later edits to the positions need a rebuild.
//
// The packed streams `Build` takes are little-endian: positions are f32 x, y, z
// per vertex, triangles are u32 i, j, k per triangle.
//
// @tier L1 · shared

#include <engine/core/math/MeshView.hpp>
#include <engine/core/math/Shapes.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace engine::core::math::tree {

	// A tree over `triangleCount` triangles, or nullopt when a stream is too
	// short or an index names no vertex.
	std::optional<std::vector<std::byte>>
	Build(ConstBytes positions, ConstBytes triangles, uint32_t triangleCount);

	// A tree over any mesh that passes `Validate`, or nullopt when it does not.
	std::optional<std::vector<std::byte>> Build(const MeshView &mesh);

	// Whether `tree` has the shape `Build` writes. Every query checks.
	bool IsTree(ConstBytes tree);

	uint32_t TriangleCount(ConstBytes tree);

	// The triangle a ray met in a tree, its distance, weights and the point hit.
	struct Hit {
		uint32_t Triangle = 0;
		float Distance = 0.0f;
		Barycentric Weights;
		Vector3 Position;
	};

	// The nearest triangle the ray meets in `tree`, see
	// `raycast::Triangle`.
	std::optional<Hit>
	Cast(ConstBytes tree, const Vector3 &origin, const Vector3 &direction, float limit, bool twoSided);

	// Every triangle the ray meets in `tree`, nearest first.
	std::vector<Hit>
	CastAll(ConstBytes tree, const Vector3 &origin, const Vector3 &direction, float limit, bool twoSided);

	// The point on the surface in `tree` closest to `point`, no further than
	// `limit`. `Distance` is the straight-line distance to it.
	std::optional<Hit> Closest(ConstBytes tree, const Vector3 &point, float limit);

	// The same three asked of a mesh without a tree, by trying every triangle:
	// cheaper than building one for a single question. The mesh must be whole,
	// see `Validate`. Where two triangles tie for nearest, a tree may name the
	// other one.
	std::optional<Hit>
	Cast(const MeshView &mesh, const Vector3 &origin, const Vector3 &direction, float limit, bool twoSided);
	std::vector<Hit> CastAll(
		const MeshView &mesh, const Vector3 &origin, const Vector3 &direction, float limit, bool twoSided
	);
	std::optional<Hit> Closest(const MeshView &mesh, const Vector3 &point, float limit);
}
