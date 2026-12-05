#pragma once

// Geometry nodes: small, pure operations that build and combine triangle
// meshes, for `GeometryService` and anything native that needs one.
//
// A mesh is positions and counter-clockwise triangle indices (front faces
// face the viewer). Loops and paths are point lists; a loop is closed.
//
//   Tube        a circle swept along a path
//   Lathe       a profile (X is radius, Y is height) turned about +Y
//   Cap         a loop closed by a fan, domed along its normal
//   Stitch      a band between two loops, resampled to one count; it faces
//               out when the loops run counter-clockwise about a to b
//   Merge       two meshes as one
//   Subdivide   every triangle split into four
//   Mirror      reflected across a plane through the origin and joined
//   Weld        vertices closer than a tolerance made one
//   Scatter     points spread over the surface by area, deterministically
//
// @tier L1 · shared

#include <engine/core/Geometry.hpp>
#include <engine/core/types/Vector3.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace engine::core::mesh_ops {

	// An indexed triangle mesh: three indices per triangle into Positions.
	struct Mesh {
		std::vector<Vector3> Positions;
		std::vector<uint32_t> Indices;
	};

	Mesh Tube(std::span<const Vector3> path, float radius, uint32_t sides, bool closed);
	Mesh Lathe(std::span<const Vector3> profile, uint32_t sides);
	Mesh Cap(std::span<const Vector3> loop, float dome);
	Mesh Stitch(std::span<const Vector3> a, std::span<const Vector3> b);
	Mesh Merge(const Mesh &a, const Mesh &b);
	Mesh Subdivide(const Mesh &mesh);

	// `axis` 0, 1 or 2 is the plane x = 0, y = 0 or z = 0.
	Mesh Mirror(const Mesh &mesh, int axis);

	Mesh Weld(const Mesh &mesh, float tolerance);

	// The loop as `count` points evenly spaced along its length.
	std::vector<Vector3> Resample(std::span<const Vector3> loop, uint32_t count);

	// A point on a mesh's surface: a triangle and the barycentric weights on it.
	struct SurfacePoint {
		uint32_t Triangle = 0;
		geometry::Barycentric Weights;
	};

	// `count` points over the surface, each triangle drawn by its area, from
	// `seed`. The same mesh and seed always give the same points.
	std::vector<SurfacePoint> Scatter(const Mesh &mesh, uint32_t count, uint32_t seed);

	// Whether every index names a vertex and the count is whole triangles.
	bool Valid(const Mesh &mesh);
}
