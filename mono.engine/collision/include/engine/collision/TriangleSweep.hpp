#pragma once

// The triangles of a mesh a moving box may meet, nearest first.
//
// `OverlapTriangles` lists everything in a box, so a caller looking for the first
// touch along a path had to list all of the path's surroundings. This walks the
// same hierarchy along the path and stops where the caller has what it needs.
//
// @tier L5 · shared

#include <engine/collision/TriangleMesh.hpp>
#include <engine/core/math/Raycast.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/core/types/Vector3.hpp>

#include <array>
#include <cstddef>
#include <cstdint>

namespace engine::collision {

	// Calls `visit(triangle, entry)` for the triangles whose bound the box meets on
	// its way. `entry` is how far along that begins, and no triangle touches the box
	// before it. Nearer branches of the mesh come first, which is close to sorted
	// and not sorted.
	//
	// @param mesh      The mesh, in the same space as `box`.
	// @param box       The box where it starts.
	// @param direction The way it goes, of unit length, or zero to stand still.
	// @param distance  How far it goes, in metres.
	// @param visit     Answers how much of the path still matters. Triangles that
	//                  begin past that are left out, one that begins exactly
	//                  there is not.
	template <class Visit>
	void SweepTriangles(
		const TriangleMesh &mesh,
		const core::AABB &box,
		const core::Vector3 &direction,
		float distance,
		Visit &&visit
	) {
		if (mesh.Hierarchy.empty()) return;
		const core::Vector3 half = box.Size() * 0.5f;
		const core::Ray path{box.Centre(), direction};
		const core::math::raycast::Reciprocal reciprocal{direction};
		float reach = distance;
		const auto window = [&](const core::AABB &bound) {
			return core::math::raycast::BoxWindow(
				path, reciprocal, core::AABB{bound.Minimum - half, bound.Maximum + half}, reach
			);
		};

		struct Pending {
			uint32_t Node;
			float Entry;
		};
		// One sibling a level waits here, and the hierarchy halves its triangles.
		std::array<Pending, 64> stack;
		size_t waiting = 0;
		if (const auto whole = window(mesh.Hierarchy[0].Bounds); whole.Touched)
			stack[waiting++] = {0, whole.Entry};
		while (waiting != 0) {
			const Pending next = stack[--waiting];
			if (next.Entry > reach) continue;
			const TriangleBvhNode &node = mesh.Hierarchy[next.Node];
			if (node.Leaf()) {
				for (uint32_t offset = 0; offset < node.Count; offset++) {
					const uint32_t triangle = mesh.HierarchyTriangles[node.First + offset];
					const auto met = window(mesh.TriangleBounds[triangle]);
					if (met.Touched) reach = visit(triangle, met.Entry);
				}
				continue;
			}
			const auto left = window(mesh.Hierarchy[node.Left].Bounds);
			const auto right = window(mesh.Hierarchy[node.Right].Bounds);
			const bool leftFirst = !right.Touched || (left.Touched && left.Entry <= right.Entry);
			const Pending near =
				leftFirst ? Pending{node.Left, left.Entry} : Pending{node.Right, right.Entry};
			const Pending far = leftFirst ? Pending{node.Right, right.Entry} : Pending{node.Left, left.Entry};
			if (left.Touched && right.Touched) stack[waiting++] = far;
			if (left.Touched || right.Touched) stack[waiting++] = near;
		}
	}
}
