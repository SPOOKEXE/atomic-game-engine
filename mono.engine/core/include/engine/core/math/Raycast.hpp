#pragma once

// One ray against one shape.
//
// Conventions shared by every function here and by the queries built on them:
//
// - **The distance is the entry distance.** A ray starting inside a solid
//   reports zero, not the way out.
// - **The normal is the surface entered through**, pointing out of the shape.
// - **Only an entry within `limit` counts.**
// - **Distances are in multiples of the ray's direction**, so a segment is a
//   `Ray` from one end whose direction reaches the other, with a limit of 1.
//   `Sphere` alone needs a unit direction.
//
// Inline, because the physics and spatial query loops call these per candidate.
//
// @tier L1 · shared

#include <engine/core/math/Shapes.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/core/types/Ray.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

namespace engine::core::math::raycast {

	// Below this a direction component counts as parallel to its pair of planes.
	//
	// Far below anything a unit direction can hold on all three axes at once,
	// and well clear of where the reciprocal becomes infinite (about 1e-38).
	inline constexpr float PARALLEL_EPSILON = 1e-20f;

	// One divided by a ray's direction, and which axes have no direction.
	//
	// The loop invariant of testing one ray against many boxes: compute it once
	// outside the loop.
	struct Reciprocal {
		// Zero on a parallel axis, where the value is never read.
		float Inverse[3] = {0.0f, 0.0f, 0.0f};
		bool Parallel[3] = {false, false, false};

		explicit Reciprocal(const Vector3 &direction) {
			const float components[3] = {direction.X, direction.Y, direction.Z};
			for (int axis = 0; axis < 3; axis++) {
				Parallel[axis] = std::abs(components[axis]) < PARALLEL_EPSILON;
				Inverse[axis] = Parallel[axis] ? 0.0f : 1.0f / components[axis];
			}
		}
	};

	// What a ray did to one solid.
	struct Hit {
		bool Touched = false;

		// How far along the ray the entry is, zero for an origin inside.
		float Distance = 0.0f;

		// The outward normal of the face entered through. For an origin already
		// inside a box it is the face whose plane the ray crossed last.
		Vector3 Normal;
	};

	// A ray against an axis-aligned box, keeping the entry.
	inline Hit Box(const Ray &ray, const Reciprocal &reciprocal, const AABB &box, float limit) {
		const float origin[3] = {ray.Origin.X, ray.Origin.Y, ray.Origin.Z};
		const float direction[3] = {ray.Direction.X, ray.Direction.Y, ray.Direction.Z};
		const float minimum[3] = {box.Minimum.X, box.Minimum.Y, box.Minimum.Z};
		const float maximum[3] = {box.Maximum.X, box.Maximum.Y, box.Maximum.Z};

		float entry = -std::numeric_limits<float>::infinity();
		float exit = std::numeric_limits<float>::infinity();
		int entryAxis = -1;

		for (int axis = 0; axis < 3; axis++) {
			if (reciprocal.Parallel[axis]) {
				// Answered without arithmetic. With an infinite reciprocal and
				// the origin exactly on a plane, zero times infinity is a NaN,
				// which compares false both ways and loses the hit and the miss.
				if (origin[axis] < minimum[axis] || origin[axis] > maximum[axis]) return {};
				continue;
			}

			float near = (minimum[axis] - origin[axis]) * reciprocal.Inverse[axis];
			float far = (maximum[axis] - origin[axis]) * reciprocal.Inverse[axis];
			if (near > far) {
				const float swapped = near;
				near = far;
				far = swapped;
			}
			if (near > entry) {
				entry = near;
				entryAxis = axis;
			}
			if (far < exit) exit = far;
		}

		// Parallel on every axis: no direction, so nothing was crossed.
		if (entryAxis < 0) return {};

		// The slabs never overlap, the box is behind, or it is past the limit.
		if (entry > exit || exit < 0.0f || entry > limit) return {};

		// Travelling in +X enters through the face whose outward normal is -X.
		const float sign = direction[entryAxis] > 0.0f ? -1.0f : 1.0f;
		return Hit{
			true,
			entry > 0.0f ? entry : 0.0f,
			Vector3{
				entryAxis == 0 ? sign : 0.0f,
				entryAxis == 1 ? sign : 0.0f,
				entryAxis == 2 ? sign : 0.0f,
			},
		};
	}

	inline Hit Box(const Ray &ray, const AABB &box, float limit) {
		return Box(ray, Reciprocal{ray.Direction}, box, limit);
	}

	// A ray against a turned box. The normal is in world space.
	inline Hit Box(const Ray &ray, const OrientedBox &box, float limit) {
		const Ray local{
			box.Frame.PointToObjectSpace(ray.Origin), box.Frame.VectorToObjectSpace(ray.Direction)
		};
		Hit hit = Box(local, AABB{-box.HalfExtent, box.HalfExtent}, limit);
		if (hit.Touched) hit.Normal = box.Frame.VectorToWorldSpace(hit.Normal);
		return hit;
	}

	// The stretch of a ray inside a box, clamped to [0, limit].
	struct Window {
		bool Touched = false;
		float Entry = 0.0f;
		float Exit = 0.0f;
	};

	// The same slab test keeping the way out as well, for a caller that needs
	// how long the ray stays inside rather than which face it came in by.
	inline Window BoxWindow(const Ray &ray, const Reciprocal &reciprocal, const AABB &box, float limit) {
		const float origin[3] = {ray.Origin.X, ray.Origin.Y, ray.Origin.Z};
		const float minimum[3] = {box.Minimum.X, box.Minimum.Y, box.Minimum.Z};
		const float maximum[3] = {box.Maximum.X, box.Maximum.Y, box.Maximum.Z};

		float entry = 0.0f;
		float exit = limit;
		for (int axis = 0; axis < 3; axis++) {
			if (reciprocal.Parallel[axis]) {
				if (origin[axis] < minimum[axis] || origin[axis] > maximum[axis]) return {};
				continue;
			}
			const float first = (minimum[axis] - origin[axis]) * reciprocal.Inverse[axis];
			const float second = (maximum[axis] - origin[axis]) * reciprocal.Inverse[axis];
			entry = std::max(entry, first < second ? first : second);
			exit = std::min(exit, first < second ? second : first);
		}
		if (entry > exit) return {};
		return Window{true, entry, exit};
	}

	inline Window BoxWindow(const Ray &ray, const AABB &box, float limit) {
		return BoxWindow(ray, Reciprocal{ray.Direction}, box, limit);
	}

	// A ray with a **unit** direction against a sphere.
	inline Hit Sphere(const Ray &ray, const math::Sphere &sphere, float limit) {
		const Vector3 offset = ray.Origin - sphere.Centre;
		const float along = offset.Dot(ray.Direction);
		const float gap = offset.MagnitudeSquared() - sphere.Radius * sphere.Radius;

		if (gap <= 0.0f) {
			return Hit{true, 0.0f, offset.MagnitudeSquared() > 0.0f ? offset.Unit() : -ray.Direction};
		}

		// Outside and pointing away.
		if (along > 0.0f) return {};
		const float discriminant = along * along - gap;
		if (discriminant < 0.0f) return {};
		const float distance = -along - std::sqrt(discriminant);
		if (distance > limit) return {};
		return Hit{true, distance, (ray.PointAt(distance) - sphere.Centre).Unit()};
	}

	// How far along the ray a plane is, from either side.
	//
	// @param grazing The smallest size of `direction . normal` that still counts
	//                as crossing. Near parallel the crossing is far away and
	//                swings wildly for a small turn of the ray.
	inline std::optional<float>
	Plane(const Ray &ray, const math::Plane &plane, float limit, float grazing = 1e-6f) {
		const float facing = plane.Normal.Dot(ray.Direction);
		if (!(std::abs(facing) > grazing)) return std::nullopt;
		const float distance = plane.Normal.Dot(plane.Point - ray.Origin) / facing;
		if (!(distance > 0.0f) || distance > limit) return std::nullopt;
		return distance;
	}

	// Where a ray met a triangle: the distance and the weights there.
	struct TriangleHit {
		float Distance = 0.0f;
		Barycentric Weights;
	};

	// Where the ray's whole line, ahead or behind, passes through a triangle
	// (Moller-Trumbore).
	//
	// @param parallel Determinants smaller than this are a line along the
	//                 surface, which has no entry point.
	// @param twoSided False skips a triangle seen from behind.
	inline std::optional<TriangleHit>
	TriangleLine(const Ray &ray, const math::Triangle &triangle, float parallel, bool twoSided) {
		const Vector3 e1 = triangle.B - triangle.A, e2 = triangle.C - triangle.A;
		const Vector3 p = ray.Direction.Cross(e2);
		// Positive against the front face: -direction . ((b - a) x (c - a)).
		const float determinant = e1.Dot(p);
		if ((twoSided ? std::abs(determinant) : determinant) < parallel) return std::nullopt;
		const float inverse = 1.0f / determinant;
		const Vector3 s = ray.Origin - triangle.A;
		const float u = s.Dot(p) * inverse;
		if (u < 0.0f || u > 1.0f) return std::nullopt;
		const Vector3 q = s.Cross(e1);
		const float v = ray.Direction.Dot(q) * inverse;
		if (v < 0.0f || u + v > 1.0f) return std::nullopt;
		return TriangleHit{e2.Dot(q) * inverse, {1.0f - u - v, u, v}};
	}

	// A ray against one triangle, at a distance above zero and up to `limit`.
	inline std::optional<TriangleHit>
	Triangle(const Ray &ray, const math::Triangle &triangle, float limit, bool twoSided) {
		const auto hit = TriangleLine(ray, triangle, 1e-12f, twoSided);
		if (!hit || !(hit->Distance > 0.0f) || hit->Distance > limit) return std::nullopt;
		return hit;
	}

	// Where a ray met a quad: the distance and the (u, v) there, see `math::Quad`.
	struct QuadHit {
		float Distance = 0.0f;
		float U = 0.0f;
		float V = 0.0f;
	};

	// A ray against a quad, split the way `math::Quad` says.
	inline std::optional<QuadHit> Quad(const Ray &ray, const math::Quad &quad, float limit, bool twoSided) {
		const auto first = Triangle(ray, {quad.A, quad.B, quad.C}, limit, twoSided);
		const auto second = Triangle(ray, {quad.A, quad.C, quad.D}, limit, twoSided);
		// A bent quad can be met twice; the nearer half wins.
		if (first && (!second || first->Distance <= second->Distance))
			return QuadHit{first->Distance, first->Weights.B + first->Weights.C, first->Weights.C};
		if (second)
			return QuadHit{second->Distance, second->Weights.B, second->Weights.B + second->Weights.C};
		return std::nullopt;
	}
}
