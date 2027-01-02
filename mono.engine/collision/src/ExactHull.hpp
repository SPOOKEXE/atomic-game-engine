#pragma once

// The hull of a cloud that floating-point planes cannot judge.
//
// A point close to the line of an edge makes a sliver, and the plane of a sliver
// can face anywhere. Here every test is on whole numbers and exact, so a sliver
// faces the way it has to.

#include <engine/core/types/Vector3.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::collision {

	// One outward triangle and its plane, in the cloud's own space.
	struct ExactFacet {
		std::array<uint32_t, 3> Vertex{};
		core::Vector3 Normal;
		// The corner of the hull furthest along `Normal`, so rounding cuts none off.
		float Offset = 0.0f;
	};

	// Grows a hull by the point furthest outside, until the rest are within
	// `tolerance` or the corners run out.
	//
	// The grid has 2^16 steps along each axis of the cloud's box, which is how a
	// packed mesh stores its points, so nothing of such a mesh is rounded.
	//
	// @param points         Finite points.
	// @param tolerance      A distance in the cloud's units.
	// @param maximumCorners How many corners the hull may have.
	// @param furthest       How far outside the point is that was left out most.
	// @return The triangles of a closed hull, or nothing when the cloud is flat
	//         on that grid.
	std::vector<ExactFacet> BuildExactHull(
		std::span<const core::Vector3> points, float tolerance, size_t maximumCorners, float &furthest
	);
}
