#pragma once

// Closest points on segments, between two of them, and against a ray or a line.
//
// @tier L1 · shared

#include <engine/core/math/Shapes.hpp>
#include <engine/core/types/Ray.hpp>

#include <algorithm>
#include <optional>

namespace engine::core::math::segments {

	constexpr Vector3 PointAt(const Segment &segment, float along) {
		return segment.From + (segment.To - segment.From) * along;
	}

	// How far along a segment, 0 to 1, its closest point to `p` is.
	inline float Closest(const Vector3 &p, const Segment &segment) {
		const Vector3 edge = segment.To - segment.From;
		const float length = edge.Dot(edge);
		return length > 0.0f ? std::clamp((p - segment.From).Dot(edge) / length, 0.0f, 1.0f) : 0.0f;
	}

	// Two places, each 0 to 1 along its own segment.
	struct Pair {
		float First = 0.0f;
		float Second = 0.0f;
	};

	// Where two segments come closest (Ericson, Real-Time Collision Detection,
	// 5.1.9). Either may be a single point. Parallel segments answer from the
	// start of the first.
	inline Pair ClosestBetween(const Segment &first, const Segment &second) {
		const Vector3 d1 = first.To - first.From, d2 = second.To - second.From, r = first.From - second.From;
		const float a = d1.Dot(d1), e = d2.Dot(d2), f = d2.Dot(r);
		if (a <= 1e-12f && e <= 1e-12f) return {};
		if (a <= 1e-12f) return {0.0f, std::clamp(f / e, 0.0f, 1.0f)};
		const float c = d1.Dot(r);
		if (e <= 1e-12f) return {std::clamp(-c / a, 0.0f, 1.0f), 0.0f};
		const float b = d1.Dot(d2), determinant = a * e - b * b;
		const float s = determinant > 1e-12f ? std::clamp((b * f - c * e) / determinant, 0.0f, 1.0f) : 0.0f;
		const float t = (b * s + f) / e;
		// The second point ran off its segment: clamp it and solve the first again.
		if (t < 0.0f) return {std::clamp(-c / a, 0.0f, 1.0f), 0.0f};
		if (t > 1.0f) return {std::clamp((b - c) / a, 0.0f, 1.0f), 1.0f};
		return {s, t};
	}

	// Where a ray and a segment come closest.
	struct RayPair {
		// Along the ray, in multiples of its direction, never behind it.
		float Distance = 0.0f;
		// 0 to 1 along the segment.
		float Along = 0.0f;
		// Between the two points.
		float GapSquared = 0.0f;
	};

	// Nullopt when the ray has no direction or the segment no length.
	inline std::optional<RayPair> ClosestToRay(const Ray &ray, const Segment &segment) {
		const Vector3 edge = segment.To - segment.From, offset = ray.Origin - segment.From;
		const float rayLength = ray.Direction.Dot(ray.Direction), edgeLength = edge.Dot(edge);
		if (!(rayLength > 0.0f) || !(edgeLength > 0.0f)) return std::nullopt;
		const float together = ray.Direction.Dot(edge);
		const float rayOffset = ray.Direction.Dot(offset), edgeOffset = edge.Dot(offset);
		const float determinant = rayLength * edgeLength - together * together;
		float distance =
			determinant > 0.0f ? (together * edgeOffset - edgeLength * rayOffset) / determinant : 0.0f;
		distance = std::max(distance, 0.0f);
		const float along = std::clamp((together * distance + edgeOffset) / edgeLength, 0.0f, 1.0f);
		distance = std::max((together * along - rayOffset) / rayLength, 0.0f);
		const Vector3 gap = ray.Origin + ray.Direction * distance - (segment.From + edge * along);
		return RayPair{distance, along, gap.Dot(gap)};
	}

	// How far along the endless line through `origin` in the unit direction
	// `axis` its closest approach to a ray with a unit direction is. Nullopt
	// when the two are almost parallel and the answer would run off to infinity.
	inline std::optional<float> ClosestOnLine(const Vector3 &origin, const Vector3 &axis, const Ray &ray) {
		const Vector3 between = ray.Origin - origin;
		const float together = axis.Dot(ray.Direction);
		const float determinant = 1.0f - together * together;
		if (determinant < 1e-4f) return std::nullopt;
		return (between.Dot(axis) - together * between.Dot(ray.Direction)) / determinant;
	}
}
