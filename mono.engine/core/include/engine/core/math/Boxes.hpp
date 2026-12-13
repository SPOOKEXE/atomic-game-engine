#pragma once

// Turned boxes, and the distances `AABB` itself has no member for.
//
// @tier L1 · shared

#include <engine/core/math/Shapes.hpp>
#include <engine/core/types/AABB.hpp>

#include <algorithm>

namespace engine::core::math::boxes {

	// Squared distance from `p` to a box, zero inside.
	constexpr float DistanceSquared(const Vector3 &p, const AABB &box) {
		const float dx = std::max({box.Minimum.X - p.X, 0.0f, p.X - box.Maximum.X});
		const float dy = std::max({box.Minimum.Y - p.Y, 0.0f, p.Y - box.Maximum.Y});
		const float dz = std::max({box.Minimum.Z - p.Z, 0.0f, p.Z - box.Maximum.Z});
		return dx * dx + dy * dy + dz * dz;
	}

	// The point of a box closest to `p`; `p` itself when it is inside.
	inline Vector3 Closest(const Vector3 &p, const OrientedBox &box) {
		const AABB local{-box.HalfExtent, box.HalfExtent};
		const Vector3 at = box.Frame.PointToObjectSpace(p);
		return local.Contains(at) ? p : box.Frame.PointToWorldSpace(local.ClosestPoint(at));
	}

	inline bool Contains(const OrientedBox &box, const Vector3 &p) {
		return AABB{-box.HalfExtent, box.HalfExtent}.Contains(box.Frame.PointToObjectSpace(p));
	}

	// The smallest world-aligned box around a turned one.
	inline AABB Bounds(const OrientedBox &box) {
		return OrientedBoxBounds(box.Frame, box.HalfExtent);
	}
}
