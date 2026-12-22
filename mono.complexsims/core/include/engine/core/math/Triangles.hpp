#pragma once

// One triangle at a time: closest point, weights, normal and area.
//
// @tier L1 · shared

#include <engine/core/math/Shapes.hpp>

#include <cmath>
#include <cstdint>

namespace engine::core::math::triangles {

	// The part of a triangle a closest point lies on.
	enum class Feature : uint8_t { Face, A, B, C, AB, BC, CA };

	// How many corners carry the point: 3 on the face, 2 on an edge, 1 at a corner.
	constexpr int CornersOf(Feature feature) {
		return feature == Feature::Face ? 3 : (feature <= Feature::C ? 1 : 2);
	}

	// The point of a triangle closest to another, as weights.
	struct Nearest {
		Barycentric Weights;
		Feature On = Feature::Face;
	};

	// The closest point of a triangle to `p` (Ericson, Real-Time Collision
	// Detection, 5.1.5). A triangle with no area still answers with one of its
	// corners or a point on an edge.
	inline Nearest Closest(const Vector3 &p, const Triangle &triangle) {
		const Vector3 ab = triangle.B - triangle.A, ac = triangle.C - triangle.A, ap = p - triangle.A;
		const float d1 = ab.Dot(ap), d2 = ac.Dot(ap);
		if (d1 <= 0.0f && d2 <= 0.0f) return {{1, 0, 0}, Feature::A};
		const Vector3 bp = p - triangle.B;
		const float d3 = ab.Dot(bp), d4 = ac.Dot(bp);
		if (d3 >= 0.0f && d4 <= d3) return {{0, 1, 0}, Feature::B};

		// A span of zero length is two corners in one place: take the first.
		const auto along = [](float part, float span) { return span != 0.0f ? part / span : 0.0f; };
		const float vc = d1 * d4 - d3 * d2;
		if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
			const float v = along(d1, d1 - d3);
			return {{1 - v, v, 0}, Feature::AB};
		}
		const Vector3 cp = p - triangle.C;
		const float d5 = ab.Dot(cp), d6 = ac.Dot(cp);
		if (d6 >= 0.0f && d5 <= d6) return {{0, 0, 1}, Feature::C};
		const float vb = d5 * d2 - d1 * d6;
		if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
			const float w = along(d2, d2 - d6);
			return {{1 - w, 0, w}, Feature::CA};
		}
		const float va = d3 * d6 - d5 * d4;
		if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
			const float w = along(d4 - d3, (d4 - d3) + (d5 - d6));
			return {{0, 1 - w, w}, Feature::BC};
		}
		const float sum = va + vb + vc;
		if (!(std::abs(sum) > 0.0f)) return {{1, 0, 0}, Feature::A};
		const float scale = 1.0f / sum;
		const float v = vb * scale, w = vc * scale;
		return {{1 - v - w, v, w}, Feature::Face};
	}

	// The point at `weights` on a triangle.
	constexpr Vector3 Evaluate(const Triangle &triangle, const Barycentric &weights) {
		return triangle.A * weights.A + triangle.B * weights.B + triangle.C * weights.C;
	}

	// The point of a triangle closest to `p`.
	inline Vector3 ClosestPoint(const Vector3 &p, const Triangle &triangle) {
		return Evaluate(triangle, Closest(p, triangle).Weights);
	}

	// The weights of `p` moved straight onto the triangle's plane. Outside the
	// triangle some are negative. A triangle with no area answers corner A.
	inline Barycentric WeightsOf(const Vector3 &p, const Triangle &triangle) {
		const Vector3 ab = triangle.B - triangle.A, ac = triangle.C - triangle.A, ap = p - triangle.A;
		const float aa = ab.Dot(ab), bb = ab.Dot(ac), cc = ac.Dot(ac);
		const float pa = ap.Dot(ab), pc = ap.Dot(ac);
		const float area = aa * cc - bb * bb;
		if (!(area > 0.0f)) return {1, 0, 0};
		const float v = (cc * pa - bb * pc) / area, w = (aa * pc - bb * pa) / area;
		return {1 - v - w, v, w};
	}

	// The unit normal by the right-hand rule, or zero when there is no area.
	inline Vector3 Normal(const Triangle &triangle) {
		const Vector3 n = (triangle.B - triangle.A).Cross(triangle.C - triangle.A);
		const float length = std::sqrt(n.MagnitudeSquared());
		return length > 0.0f ? n / length : Vector3{};
	}

	inline float Area(const Triangle &triangle) {
		return 0.5f * std::sqrt((triangle.B - triangle.A).Cross(triangle.C - triangle.A).MagnitudeSquared());
	}
}
