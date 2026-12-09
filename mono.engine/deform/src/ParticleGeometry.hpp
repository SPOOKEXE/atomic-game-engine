#pragma once

// Geometry the particle solvers share: lengths, the nearest point on a
// collider's shape in its own frame, when a segment enters one, and the
// closest points of two segments, and the nearest point of a triangle.
//
// @tier L9 · shared

#include <engine/deform/ParticleSystem.hpp>

#include <algorithm>
#include <cmath>

namespace engine::deform::detail {

	inline float ParticleLength(const Vector3 &v) {
		return std::sqrt(v.MagnitudeSquared());
	}

	// Six times the signed volume of the tetrahedron.
	inline float SixVolume(const Vector3 &a, const Vector3 &b, const Vector3 &c, const Vector3 &d) {
		return (b - a).Cross(c - a).Dot(d - a);
	}

	inline Vector3 ParticleLerp(const Vector3 &a, const Vector3 &b, float t) {
		return a + (b - a) * t;
	}

	// The nearest surface point of a shape at the origin of its own frame,
	// as for ClosestOnCollider.
	inline void ClosestLocal(
		ColliderShape shape,
		const Vector3 &size,
		const Vector3 &point,
		Vector3 &surface,
		Vector3 &normal,
		float &depth
	) {
		switch (shape) {
		case ColliderShape::Sphere:
		case ColliderShape::Capsule: {
			Vector3 centre;
			if (shape == ColliderShape::Capsule) centre.Y = std::clamp(point.Y, -size.Y, size.Y);
			const Vector3 offset = point - centre;
			const float distance = ParticleLength(offset);
			normal = distance > 1e-9f ? offset / distance : Vector3(0, 1, 0);
			surface = centre + normal * size.X;
			depth = size.X - distance;
			return;
		}
		case ColliderShape::Plane:
			normal = Vector3(0, 1, 0);
			surface = Vector3(point.X, 0, point.Z);
			depth = -point.Y;
			return;
		case ColliderShape::Box: {
			const Vector3 &h = size;
			const Vector3 clamped(
				std::clamp(point.X, -h.X, h.X), std::clamp(point.Y, -h.Y, h.Y), std::clamp(point.Z, -h.Z, h.Z)
			);
			if (clamped == point) {
				// Inside: out through the nearest face.
				const float faces[3] = {
					h.X - std::abs(point.X), h.Y - std::abs(point.Y), h.Z - std::abs(point.Z)
				};
				const int axis =
					faces[0] <= faces[1] && faces[0] <= faces[2] ? 0 : (faces[1] <= faces[2] ? 1 : 2);
				surface = point;
				if (axis == 0) {
					normal = Vector3(point.X < 0 ? -1.0f : 1.0f, 0, 0);
					surface.X = normal.X * h.X;
				} else if (axis == 1) {
					normal = Vector3(0, point.Y < 0 ? -1.0f : 1.0f, 0);
					surface.Y = normal.Y * h.Y;
				} else {
					normal = Vector3(0, 0, point.Z < 0 ? -1.0f : 1.0f);
					surface.Z = normal.Z * h.Z;
				}
				depth = faces[axis];
				return;
			}
			const Vector3 offset = point - clamped;
			const float distance = ParticleLength(offset);
			surface = clamped;
			normal = offset / distance;
			depth = -distance;
			return;
		}
		}
	}

	// The first time in [0, 1] at which the segment from `a` to `b` enters
	// a sphere of `radius` at `centre`, or a negative number.
	inline float EnterSphere(const Vector3 &a, const Vector3 &b, const Vector3 &centre, float radius) {
		const Vector3 d = b - a, m = a - centre;
		const float qa = d.Dot(d), qb = m.Dot(d), qc = m.Dot(m) - radius * radius;
		if (qc <= 0.0f || qa < 1e-18f) return -1.0f;
		const float disc = qb * qb - qa * qc;
		if (disc < 0.0f) return -1.0f;
		const float t = (-qb - std::sqrt(disc)) / qa;
		return t >= 0.0f && t <= 1.0f ? t : -1.0f;
	}

	// The first time in [0, 1] at which the segment from `a` to `b` (in a
	// shape's own frame) enters the shape grown by `grow`, or a negative
	// number when it does not or starts inside.
	inline float
	Enter(ColliderShape shape, const Vector3 &size, float grow, const Vector3 &a, const Vector3 &b) {
		switch (shape) {
		case ColliderShape::Sphere:
			return EnterSphere(a, b, Vector3(), size.X + grow);
		case ColliderShape::Capsule: {
			const float r = size.X + grow, half = size.Y;
			float best = -1.0f;
			auto keep = [&](float t) {
				if (t >= 0.0f && t <= 1.0f && (best < 0.0f || t < best)) best = t;
			};
			// The side: a cylinder about Y, between the caps.
			const float dx = b.X - a.X, dz = b.Z - a.Z;
			const float qa = dx * dx + dz * dz, qb = a.X * dx + a.Z * dz, qc = a.X * a.X + a.Z * a.Z - r * r;
			if (qc > 0.0f && qa > 1e-18f) {
				const float disc = qb * qb - qa * qc;
				if (disc >= 0.0f) {
					const float t = (-qb - std::sqrt(disc)) / qa;
					const float y = a.Y + (b.Y - a.Y) * t;
					if (y >= -half && y <= half) keep(t);
				}
			}
			keep(EnterSphere(a, b, Vector3(0, half, 0), r));
			keep(EnterSphere(a, b, Vector3(0, -half, 0), r));
			return best;
		}
		case ColliderShape::Box: {
			// The box grown by `grow` on every side; its rounded corners are
			// left to the nearest-point push that follows.
			const float lo[3] = {-size.X - grow, -size.Y - grow, -size.Z - grow};
			const float hi[3] = {size.X + grow, size.Y + grow, size.Z + grow};
			const float pa[3] = {a.X, a.Y, a.Z}, pd[3] = {b.X - a.X, b.Y - a.Y, b.Z - a.Z};
			bool inside = true;
			for (int k = 0; k < 3; ++k)
				inside = inside && pa[k] > lo[k] && pa[k] < hi[k];
			if (inside) return -1.0f;
			float enter = 0.0f, leave = 1.0f;
			for (int k = 0; k < 3; ++k) {
				if (std::abs(pd[k]) < 1e-12f) {
					if (pa[k] < lo[k] || pa[k] > hi[k]) return -1.0f;
					continue;
				}
				float t0 = (lo[k] - pa[k]) / pd[k], t1 = (hi[k] - pa[k]) / pd[k];
				if (t0 > t1) std::swap(t0, t1);
				enter = std::max(enter, t0);
				leave = std::min(leave, t1);
				if (enter > leave) return -1.0f;
			}
			return enter;
		}
		case ColliderShape::Plane:
			if (a.Y < grow || b.Y >= grow) return -1.0f;
			return (a.Y - grow) / (a.Y - b.Y);
		}
		return -1.0f;
	}

	// The closest points between segments p1-q1 and p2-q2, as parameters
	// along each (Ericson, Real-Time Collision Detection, 5.1.9).
	inline void ClosestSegments(
		const Vector3 &p1, const Vector3 &q1, const Vector3 &p2, const Vector3 &q2, float &s, float &t
	) {
		const Vector3 d1 = q1 - p1, d2 = q2 - p2, r = p1 - p2;
		const float a = d1.Dot(d1), e = d2.Dot(d2), f = d2.Dot(r);
		if (a <= 1e-12f && e <= 1e-12f) {
			s = t = 0.0f;
			return;
		}
		if (a <= 1e-12f) {
			s = 0.0f;
			t = std::clamp(f / e, 0.0f, 1.0f);
			return;
		}
		const float c = d1.Dot(r);
		if (e <= 1e-12f) {
			t = 0.0f;
			s = std::clamp(-c / a, 0.0f, 1.0f);
			return;
		}
		const float b = d1.Dot(d2), denom = a * e - b * b;
		s = denom > 1e-12f ? std::clamp((b * f - c * e) / denom, 0.0f, 1.0f) : 0.0f;
		t = (b * s + f) / e;
		if (t < 0.0f) {
			t = 0.0f;
			s = std::clamp(-c / a, 0.0f, 1.0f);
		} else if (t > 1.0f) {
			t = 1.0f;
			s = std::clamp((b - c) / a, 0.0f, 1.0f);
		}
	}

	// The nearest point of triangle abc to p, its weights on the corners,
	// and how many of them are not zero (3 inside, 2 on an edge, 1 at a
	// corner); Ericson, Real-Time Collision Detection, 5.1.5.
	inline Vector3 NearestOnTriangle(
		const Vector3 &p, const Vector3 &a, const Vector3 &b, const Vector3 &c, float weights[3], int &corners
	) {
		const Vector3 ab = b - a, ac = c - a, ap = p - a;
		const float d1 = ab.Dot(ap), d2 = ac.Dot(ap);
		auto set = [&](float u, float v, float w, int k) {
			weights[0] = u;
			weights[1] = v;
			weights[2] = w;
			corners = k;
			return a * u + b * v + c * w;
		};
		if (d1 <= 0.0f && d2 <= 0.0f) return set(1, 0, 0, 1);
		const Vector3 bp = p - b;
		const float d3 = ab.Dot(bp), d4 = ac.Dot(bp);
		if (d3 >= 0.0f && d4 <= d3) return set(0, 1, 0, 1);
		const float vc = d1 * d4 - d3 * d2;
		if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
			const float v = d1 / (d1 - d3);
			return set(1 - v, v, 0, 2);
		}
		const Vector3 cp = p - c;
		const float d5 = ab.Dot(cp), d6 = ac.Dot(cp);
		if (d6 >= 0.0f && d5 <= d6) return set(0, 0, 1, 1);
		const float vb = d5 * d2 - d1 * d6;
		if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
			const float w = d2 / (d2 - d6);
			return set(1 - w, 0, w, 2);
		}
		const float va = d3 * d6 - d5 * d4;
		if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
			const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
			return set(0, 1 - w, w, 2);
		}
		const float denominator = 1.0f / (va + vb + vc);
		const float v = vb * denominator, w = vc * denominator;
		return set(1 - v - w, v, w, 3);
	}

}
