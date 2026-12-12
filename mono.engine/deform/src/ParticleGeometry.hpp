#pragma once

// Geometry the particle solvers share: lengths, a frame's transforms, when a
// particle's path is surely clear of a collider's shape, the nearest point on
// that shape in its own frame, when a segment enters one, the closest points
// of two segments, and the nearest point of a triangle.
//
// @tier L9 · shared

#include <engine/deform/ParticleSystem.hpp>

#include <algorithm>
#include <cmath>
#include <span>
#include <utility>

namespace engine::deform::detail {

	inline float ParticleLength(const Vector3 &v) {
		return std::sqrt(v.MagnitudeSquared());
	}

	// A frame's point and vector transforms with its rotation read once, for
	// the contact passes that move every particle through one frame. Each
	// gives the same result as the CFrame method of the same name.
	struct FrameMath {
		explicit FrameMath(const CFrame &frame)
			: Turn(frame.Rotation()), Back(glm::conjugate(Turn)), Position(frame.Position) {}

		Vector3 PointToObjectSpace(const Vector3 &point) const {
			return Of(Back * Glm(point - Position));
		}
		Vector3 PointToWorldSpace(const Vector3 &point) const {
			return Position + Of(Turn * Glm(point));
		}
		Vector3 VectorToObjectSpace(const Vector3 &vector) const {
			return Of(Back * Glm(vector));
		}
		Vector3 VectorToWorldSpace(const Vector3 &vector) const {
			return Of(Turn * Glm(vector));
		}

		glm::quat Turn;
		glm::quat Back;
		Vector3 Position;

	  private:
		static glm::vec3 Glm(const Vector3 &v) {
			return {v.X, v.Y, v.Z};
		}
		static Vector3 Of(const glm::vec3 &v) {
			return {v.x, v.y, v.z};
		}
	};

	// Six times the signed volume of the tetrahedron.
	inline float SixVolume(const Vector3 &a, const Vector3 &b, const Vector3 &c, const Vector3 &d) {
		return (b - a).Cross(c - a).Dot(d - a);
	}

	inline Vector3 ParticleLerp(const Vector3 &a, const Vector3 &b, float t) {
		return a + (b - a) * t;
	}

	// Whether the segment from `a` to `b` passes surely clear of a shape that
	// reaches `reach` from the origin, so a contact pass can skip it without
	// running its own tests. Only twice the reach away counts, so rounding in
	// those tests could not have found a touch, and only with both ends
	// within 256 reaches of the origin: further out the tests lose so much
	// precision that they can find touches that are not there, and they are
	// left to decide as they always have.
	inline bool SegmentBeyond(const Vector3 &a, const Vector3 &b, float reach) {
		if (!(reach > 0.0f)) return false;
		const float near = 256.0f * reach;
		for (const float c : {a.X, a.Y, a.Z, b.X, b.Y, b.Z})
			if (!(std::abs(c) < near)) return false;
		const Vector3 d = b - a;
		const float dd = d.Dot(d);
		const float t = dd > 0.0f ? std::clamp(-a.Dot(d) / dd, 0.0f, 1.0f) : 0.0f;
		return (a + d * t).MagnitudeSquared() > 4.0f * reach * reach;
	}

	// SegmentBeyond for a segment measured from a shape's centre in the
	// world, for a shape that is still and never pushed, whose frame then
	// only turns the segment: with room for the turn's rounding, and both
	// ends within 255 reaches so every turned coordinate is within 256.
	inline bool TurnedSegmentBeyond(const Vector3 &a, const Vector3 &b, float reach) {
		if (!(reach > 0.0f)) return false;
		const float near = 255.0f * reach;
		if (!(a.MagnitudeSquared() < near * near && b.MagnitudeSquared() < near * near)) return false;
		const Vector3 d = b - a;
		const float dd = d.Dot(d);
		const float t = dd > 0.0f ? std::clamp(-a.Dot(d) / dd, 0.0f, 1.0f) : 0.0f;
		return (a + d * t).MagnitudeSquared() > 4.1f * reach * reach;
	}

	// How far from the origin of its own frame a shape grown by `grow` (as
	// `Enter` grows it, a box by its faces) reaches; a plane reaches
	// everywhere.
	inline float ShapeReach(ColliderShape shape, const Vector3 &size, float grow) {
		const float g = std::max(grow, 0.0f);
		switch (shape) {
		case ColliderShape::Sphere:
			return std::abs(size.X) + g;
		case ColliderShape::Capsule:
			return std::abs(size.X) + g + std::abs(size.Y);
		case ColliderShape::Box:
			return ParticleLength(Vector3(std::abs(size.X) + g, std::abs(size.Y) + g, std::abs(size.Z) + g));
		case ColliderShape::Plane:
			break;
		}
		return INFINITY;
	}

	// Whether a particle's path from `a` to `b` (in a shape's own frame)
	// surely stays clear of the shape grown by `grow`, so the particle
	// contact pass can skip it. A box is cleared by a face: both ends past
	// one face's plane by the growth and a margin, which no rounding in the
	// box's own tests can cross. Rounder shapes are cleared by SegmentBeyond.
	inline bool
	PathClear(ColliderShape shape, const Vector3 &size, float grow, const Vector3 &a, const Vector3 &b) {
		if (shape != ColliderShape::Box) return SegmentBeyond(a, b, ShapeReach(shape, size, grow));
		const float g = std::max(grow, 0.0f);
		auto past = [&](float u, float v, float half) {
			const float face = std::abs(half) + g;
			const float margin = 1e-4f * (std::abs(u) + std::abs(v) + face) + 1e-6f;
			return (u > face + margin && v > face + margin) || (u < -face - margin && v < -face - margin);
		};
		return past(a.X, b.X, size.X) || past(a.Y, b.Y, size.Y) || past(a.Z, b.Z, size.Z);
	}

	// Whether points lie outside the prism of the triangle `p0`, `p0 + v0`,
	// `p0 + v1` as the face pass reads it: some barycentric weight it
	// computes from `d00 = v0.v0`, `d01 = v0.v1`, `d11 = v1.v1` and
	// `spread = d00 d11 - d01 d01` comes out at most zero, for every point
	// within `extent` of the origin on each axis or for one such point. Each
	// weight's numerator is linear in the point, so its value and its range
	// over the box are exact here (in double); only a weight below zero by
	// far more than the face pass's float rounding counts.
	struct PrismTest {
		PrismTest(
			const Vector3 &p0,
			const Vector3 &v0,
			const Vector3 &v1,
			float d00,
			float d01,
			float d11,
			float spread,
			const Vector3 &extent
		) {
			const double e[3] = {extent.X, extent.Y, extent.Z};
			const double a[3] = {v0.X, v0.Y, v0.Z};
			const double b[3] = {v1.X, v1.Y, v1.Z};
			Origin[0] = p0.X;
			Origin[1] = p0.Y;
			Origin[2] = p0.Z;
			// The numerators of the second and third weights for a point x
			// are (x - p0).nv and (x - p0).nu; the first weight is 1 less
			// both over `spread`.
			double scaleA = 0.0, scaleB = 0.0;
			for (int c = 0; c < 3; ++c) {
				NV[c] = double(d11) * a[c] - double(d01) * b[c];
				NU[c] = double(d00) * b[c] - double(d01) * a[c];
				CentreV -= Origin[c] * NV[c];
				CentreU -= Origin[c] * NU[c];
				RangeV += e[c] * std::abs(NV[c]);
				RangeU += e[c] * std::abs(NU[c]);
				RangeW += e[c] * std::abs(NV[c] + NU[c]);
				scaleA += (e[c] + std::abs(Origin[c])) * std::abs(a[c]);
				scaleB += (e[c] + std::abs(Origin[c])) * std::abs(b[c]);
			}
			// What float rounding could move a numerator (a few ulps of its
			// terms), with a wide margin.
			const double scaleV = std::abs(double(d11)) * scaleA + std::abs(double(d01)) * scaleB;
			const double scaleU = std::abs(double(d00)) * scaleB + std::abs(double(d01)) * scaleA;
			Whole = std::abs(double(spread));
			Margin = 1e-5 * (scaleV + scaleU + Whole);
			Sign = spread > 0.0f ? 1.0 : -1.0;
		}

		// Every point of the box.
		bool Misses() const {
			return Sign * CentreV + RangeV < -Margin || Sign * CentreU + RangeU < -Margin ||
				   Sign * (CentreV + CentreU) - RangeW - Whole > Margin;
		}

		// Which of `points` (in the box, at most 32, one bit each by index)
		// it might find inside, as NearPoints takes them.
		uint32_t Inside(std::span<const std::pair<Vector3, float>> points, const Vector3 *grid) const {
			auto outside = [&](double v, double u) {
				return v < -Margin || u < -Margin || v + u - Whole > Margin;
			};
			const double centreV = Sign * CentreV, centreU = Sign * CentreU;
			uint32_t inside = 0;
			if (grid) {
				// Each numerator is its value at the centre plus one term an
				// axis.
				const float half[3] = {grid->X, grid->Y, grid->Z};
				double tv[3][3], tu[3][3];
				for (int c = 0; c < 3; ++c)
					for (int k = 0; k < 3; ++k) {
						const double x = double(half[c] * float(k - 1));
						tv[c][k] = Sign * x * NV[c];
						tu[c][k] = Sign * x * NU[c];
					}
				for (int x = 0; x < 3; ++x)
					for (int y = 0; y < 3; ++y)
						for (int z = 0; z < 3; ++z)
							if (!outside(
									centreV + tv[0][x] + tv[1][y] + tv[2][z],
									centreU + tu[0][x] + tu[1][y] + tu[2][z]
								))
								inside |= 1u << (x * 9 + y * 3 + z);
				return inside;
			}
			for (size_t k = 0; k < points.size(); ++k) {
				const Vector3 &point = points[k].first;
				const double x[3] = {point.X, point.Y, point.Z};
				if (!outside(
						centreV + Sign * (x[0] * NV[0] + x[1] * NV[1] + x[2] * NV[2]),
						centreU + Sign * (x[0] * NU[0] + x[1] * NU[1] + x[2] * NU[2])
					))
					inside |= 1u << k;
			}
			return inside;
		}

		double Origin[3], NV[3], NU[3];
		double CentreV = 0.0, CentreU = 0.0, RangeV = 0.0, RangeU = 0.0, RangeW = 0.0;
		double Whole = 0.0, Margin = 0.0, Sign = 1.0;
	};

	// Which of a shape's `points` (at most 32, one bit each by index) lie in
	// the box round the face `p` grown by `grown`: none when that box misses
	// the box `extent` reaches on each axis. `grid`, when given, is a box's
	// half size, and the points are its corners, edge and face middles and
	// centre: `grid` times (x, y, z) for x, then y, then z from -1 to 1.
	inline uint32_t NearPoints(
		const Vector3 (&p)[3],
		float grown,
		const Vector3 &extent,
		std::span<const std::pair<Vector3, float>> points,
		const Vector3 *grid
	) {
		const Vector3 low(
			std::min({p[0].X, p[1].X, p[2].X}) - grown,
			std::min({p[0].Y, p[1].Y, p[2].Y}) - grown,
			std::min({p[0].Z, p[1].Z, p[2].Z}) - grown
		);
		const Vector3 high(
			std::max({p[0].X, p[1].X, p[2].X}) + grown,
			std::max({p[0].Y, p[1].Y, p[2].Y}) + grown,
			std::max({p[0].Z, p[1].Z, p[2].Z}) + grown
		);
		auto misses = [](float low, float high, float half) {
			return low > std::abs(half) || high < -std::abs(half);
		};
		if (misses(low.X, high.X, extent.X) || misses(low.Y, high.Y, extent.Y) ||
			misses(low.Z, high.Z, extent.Z))
			return 0;
		uint32_t near = 0;
		if (grid) {
			const float half[3] = {grid->X, grid->Y, grid->Z};
			const float lows[3] = {low.X, low.Y, low.Z}, highs[3] = {high.X, high.Y, high.Z};
			bool in[3][3];
			for (int c = 0; c < 3; ++c)
				for (int k = 0; k < 3; ++k) {
					const float v = half[c] * float(k - 1);
					in[c][k] = !(v < lows[c] || v > highs[c]);
				}
			for (int x = 0; x < 3; ++x)
				for (int y = 0; y < 3; ++y)
					for (int z = 0; z < 3; ++z)
						if (in[0][x] && in[1][y] && in[2][z]) near |= 1u << (x * 9 + y * 3 + z);
			return near;
		}
		for (size_t k = 0; k < points.size(); ++k) {
			const Vector3 &point = points[k].first;
			if (!(point.X < low.X || point.X > high.X || point.Y < low.Y || point.Y > high.Y ||
				  point.Z < low.Z || point.Z > high.Z))
				near |= 1u << k;
		}
		return near;
	}

	// How a contact on a link or face shares a gap among up to three particles
	// and the shape, all in units of the gap: how far each particle and the
	// shape go, and each particle's push (its move over its weight).
	struct ContactShares {
		float Moves[3] = {};
		float Pushes[3] = {};
		float Shape = 0.0f;
	};

	// The most a particle whose share of the contact point is `share` goes to
	// close a gap, in gaps: half as far again as the corners of a free face
	// ever need (three times their share, and 1.37), less as it has less say
	// in where that point is.
	inline float FurthestMove(float share) {
		return std::min(1.5f, 4.5f * share);
	}

	// Splits a gap by inverse masses: particle k weighs `weights[k]` and has
	// the share `shares[k]` of the point kept off the shape, which weighs
	// `shape`. A particle that would go further than FurthestMove goes that
	// far, and the others make up the rest: where a link or face is held at
	// its other corners, a free one far from the contact has almost no lever
	// there, and would be thrown to move the held ones' part. Nothing to make
	// up the rest leaves it to later passes.
	inline ContactShares
	ShareContact(std::span<const float> weights, std::span<const float> shares, float shape) {
		ContactShares out;
		bool full[3] = {};
		float scale = 0.0f;
		for (size_t pass = 0; pass <= weights.size(); ++pass) {
			float left = 1.0f, inverse = shape;
			for (size_t k = 0; k < weights.size(); ++k)
				if (full[k])
					left -= FurthestMove(shares[k]) * shares[k];
				else
					inverse += weights[k] * shares[k] * shares[k];
			scale = inverse > 1e-12f ? std::max(left, 0.0f) / inverse : 0.0f;
			bool settled = true;
			for (size_t k = 0; k < weights.size(); ++k)
				if (!full[k] && weights[k] * shares[k] * scale > FurthestMove(shares[k])) {
					full[k] = true;
					settled = false;
				}
			if (settled) break;
		}
		for (size_t k = 0; k < weights.size(); ++k) {
			out.Moves[k] = full[k] ? FurthestMove(shares[k]) : weights[k] * shares[k] * scale;
			out.Pushes[k] = full[k] ? FurthestMove(shares[k]) / weights[k] : shares[k] * scale;
		}
		out.Shape = shape * scale;
		return out;
	}

	// How far past a face a shape's point may be and still have crossed it
	// (or the face beside it, whose corners moved about as far) this substep,
	// when no corner moved further than `moved`. Further past, the point only
	// lies over a face that swung round or was flung, and is no contact.
	inline float FaceCrossing(float moved) {
		return 2.0f * moved;
	}

	// The shape's `points` (at most 32, one bit each by index) the face pass
	// might act on over the face `p` (as it is now, `q` as the substep began,
	// both in a shape's frame), each lying within `extent` of the shape's
	// centre on each axis and kept up to `wanted` off the face. A point it
	// acts on lies over the face and either within `wanted` of its plane or
	// no further past it than FaceCrossing, so within the larger of the two
	// of the face's box. Only points in that box, grown by a margin for the
	// pass's rounding, are kept (`grid` as for NearPoints). Thin triangles,
	// whose normals round badly, keep every point.
	inline uint32_t FacePoints(
		const Vector3 (&p)[3],
		const Vector3 (&q)[3],
		float area,
		const Vector3 &extent,
		std::span<const std::pair<Vector3, float>> points,
		const Vector3 *grid,
		float wanted
	) {
		const uint32_t every = points.size() >= 32 ? ~0u : (1u << points.size()) - 1u;
		const Vector3 v0 = p[1] - p[0], v1 = p[2] - p[0];
		if (!(area >= 0.01f * ParticleLength(v0) * ParticleLength(v1))) return every;
		float moved = 0.0f;
		float scale =
			std::max({std::abs(extent.X), std::abs(extent.Y), std::abs(extent.Z), std::abs(wanted)});
		for (int c = 0; c < 3; ++c) {
			moved = std::max(moved, ParticleLength(p[c] - q[c]));
			for (const float v : {p[c].X, p[c].Y, p[c].Z, q[c].X, q[c].Y, q[c].Z})
				scale = std::max(scale, std::abs(v));
		}
		const float grown = std::max(wanted, FaceCrossing(moved)) * 1.01f + 1e-3f * scale + 1e-6f;
		return NearPoints(p, grown, extent, points, grid);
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
