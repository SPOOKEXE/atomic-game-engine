#pragma once

// Distance to a plane and the point below one. A ray or a segment against a
// plane is `raycast::Plane`.
//
// @tier L1 · shared

#include <engine/core/math/Shapes.hpp>

namespace engine::core::math::planes {

	// The plane through three points, facing the side they run
	// counter-clockwise from. Its normal is zero when they are in a line.
	inline Plane Through(const Triangle &triangle) {
		return {triangle.A, (triangle.B - triangle.A).Cross(triangle.C - triangle.A).Unit()};
	}

	// Distance from `p`, positive on the side the normal points to.
	constexpr float Distance(const Vector3 &p, const Plane &plane) {
		return (p - plane.Point).Dot(plane.Normal);
	}

	constexpr Vector3 Closest(const Vector3 &p, const Plane &plane) {
		return p - plane.Normal * Distance(p, plane);
	}
}
