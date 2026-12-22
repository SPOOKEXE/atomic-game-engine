#pragma once

// One quad at a time, split into two triangles the way `math::Quad` says. A
// quad whose corners are not in one plane is bent along A to C, not curved.
//
// @tier L1 · shared

#include <engine/core/math/Shapes.hpp>
#include <engine/core/math/Triangles.hpp>

namespace engine::core::math::quads {

	// The point at (u, v), each 0 to 1.
	constexpr Vector3 Evaluate(const Quad &quad, float u, float v) {
		return u >= v ? quad.A * (1.0f - u) + quad.B * (u - v) + quad.C * v
					  : quad.A * (1.0f - v) + quad.C * u + quad.D * (v - u);
	}

	// A point on a quad.
	struct Nearest {
		Vector3 Position;
		float U = 0.0f;
		float V = 0.0f;
	};

	// The closest point of a quad to `p`.
	inline Nearest Closest(const Vector3 &p, const Quad &quad) {
		const Barycentric first = triangles::Closest(p, {quad.A, quad.B, quad.C}).Weights;
		const Barycentric second = triangles::Closest(p, {quad.A, quad.C, quad.D}).Weights;
		const Vector3 on = triangles::Evaluate({quad.A, quad.B, quad.C}, first);
		const Vector3 other = triangles::Evaluate({quad.A, quad.C, quad.D}, second);
		if ((on - p).MagnitudeSquared() <= (other - p).MagnitudeSquared())
			return {on, first.B + first.C, first.C};
		return {other, second.B, second.B + second.C};
	}

	// The unit normal across both halves, or zero when there is no area.
	inline Vector3 Normal(const Quad &quad) {
		return (quad.C - quad.A).Cross(quad.D - quad.B).Unit();
	}

	inline float Area(const Quad &quad) {
		return triangles::Area({quad.A, quad.B, quad.C}) + triangles::Area({quad.A, quad.C, quad.D});
	}
}
