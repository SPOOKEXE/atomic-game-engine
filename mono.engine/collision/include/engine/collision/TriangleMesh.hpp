#pragma once

// A triangle soup, for the collider that has to be the mesh rather than a
// convex stand-in for it.
//
// **A soup and not a solid.** There is no inside here: a triangle mesh collides
// as a surface, so a body resting on terrain is held up by the triangles it
// touches and a body that has been teleported *through* the surface is not
// pushed back out - nothing here can tell which side it should have been on.
// That is the standing difference between this and `ConvexHull`, and it is why a
// mesh collider is for static geometry. A dynamic body wants a hull.
//
// **One immutable local-space hierarchy per mesh.** Every placed instance shares
// it, so build cost and storage follow geometry rather than collider count. The
// hierarchy lives here because it indexes triangle data only and has no world,
// layer, or physics policy.
//
// @tier L5 · shared
// @since v0.17

#include <engine/core/math/Shapes.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/core/types/Vector3.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::collision {

	// One node in the mesh's median-split triangle hierarchy.
	struct TriangleBvhNode {
		// Bounds enclosing every triangle in this node.
		core::AABB Bounds;
		// First original triangle index in a leaf, or unused for an internal node.
		uint32_t First = 0;
		// Triangle count in a leaf; zero identifies an internal node.
		uint32_t Count = 0;
		// Left child node index, or an invalid index for leaves.
		uint32_t Left = 0;
		// Right child node index, or an invalid index for leaves.
		uint32_t Right = 0;

		// Reports whether this node stores a contiguous triangle range.
		bool Leaf() const {
			return Count != 0;
		}
	};

	// A triangle mesh in its own object space.
	//
	// @since v0.17
	struct TriangleMesh {
		// The vertices, referenced by `Indices`.
		std::vector<core::Vector3> Vertices;

		// Triangle list. Always a multiple of three.
		std::vector<uint32_t> Indices;

		// Each triangle's own bound, parallel to the triangle list.
		//
		// **Stored rather than derived per query.** A reached leaf rejects its
		// triangles against six floats already in order; deriving each bound there
		// would add three scattered vertex lookups to the narrowest part of the
		// query.
		std::vector<core::AABB> TriangleBounds;

		// Median-split hierarchy and its leaf triangle order. Leaves hold at most
		// four triangles, while public triangle ids remain the original ids.
		std::vector<TriangleBvhNode> Hierarchy;
		// Original triangle ids grouped into the contiguous ranges held by BVH leaves.
		std::vector<uint32_t> HierarchyTriangles;

		// The object-space bound of the whole mesh, derived by `BuildTriangleMesh`.
		core::AABB Bounds;

		// How many triangles there are.
		size_t TriangleCount() const {
			return Indices.size() / 3;
		}

		// One triangle's three corners, in the winding the mesh stored them.
		//
		// @param triangle An index below `TriangleCount()`.
		core::math::Triangle TriangleAt(size_t triangle) const {
			return {
				Vertices[Indices[triangle * 3]],
				Vertices[Indices[triangle * 3 + 1]],
				Vertices[Indices[triangle * 3 + 2]],
			};
		}
	};

	// Builds a mesh from vertices and a triangle list.
	//
	// **Every triangle is checked and the bad ones are dropped, because the
	// input is a file.** An index past the end of the vertex array, a triangle
	// with two corners the same, and a coordinate that is not finite are all
	// things a crafted or a merely broken mesh contains, and each of them
	// reaches a narrow phase as an answer rather than as a failure: a degenerate
	// triangle has no normal, so a contact against one has a direction of NaN,
	// and one NaN in a velocity is a body that leaves the world and never comes
	// back.
	//
	// **A count that is not a multiple of three loses its tail** rather than
	// being refused, which is the same choice `assets::MeshData` makes: a file
	// with one stray index is a file with one stray index, and refusing the
	// whole model over it is the less useful answer.
	//
	// @param vertices The corners.
	// @param indices  Triangle list, three indices per triangle.
	// @return The mesh, with the bad triangles gone.
	TriangleMesh
	BuildTriangleMesh(std::span<const core::Vector3> vertices, std::span<const uint32_t> indices);

	// A copy of a mesh with every vertex moved to `(vertex - centre) * stretch`.
	//
	// The same triangles under the same numbers, and the same box tree, so it
	// costs one pass over them where a build sorts.
	//
	// @param mesh    The mesh to copy.
	// @param centre  The point that lands on the origin.
	// @param stretch What each axis is multiplied by. All above zero.
	// @since v0.28
	TriangleMesh
	RefitMesh(const TriangleMesh &mesh, const core::Vector3 &centre, const core::Vector3 &stretch);

	// Every triangle whose own bound overlaps `box`, by index.
	//
	// Traverses the mesh's immutable local hierarchy. Results are sorted by
	// original triangle id, independent of hierarchy shape.
	//
	// @param mesh The mesh, in the same space as `box`.
	// @param box  The query volume, in the mesh's own space.
	// @param out  Where the indices are written, in ascending order.
	// @return How many were written, which is capped at `out.size()`.
	size_t OverlapTriangles(const TriangleMesh &mesh, const core::AABB &box, std::span<uint32_t> out);

	// Every triangle whose own bound overlaps `box`, however many there are, for a
	// caller that must not lose one: `OverlapTriangles` drops what its buffer
	// cannot hold.
	//
	// @param out Cleared, then filled in ascending order.
	void CollectOverlaps(const TriangleMesh &mesh, const core::AABB &box, std::vector<uint32_t> &out);

	// What `OverlapTriangles` does for one box.
	struct OverlapCost {
		// Hierarchy nodes and triangles whose bounds are tested.
		uint64_t Tested = 0;
		// Triangles whose bound meets the box, however many there are.
		uint64_t Triangles = 0;
	};

	// Walks `mesh` as `OverlapTriangles` would and counts, for a caller that has
	// to price the query before it runs.
	//
	// @param mesh The mesh, in the same space as `box`.
	// @param box  The query volume, in the mesh's own space.
	// @return The work of one walk; a box clear of the mesh costs one test.
	OverlapCost MeasureOverlap(const TriangleMesh &mesh, const core::AABB &box);
}
