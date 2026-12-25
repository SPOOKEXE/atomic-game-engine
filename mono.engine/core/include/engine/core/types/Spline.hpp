#pragma once

// A curve through up to `SPLINE_CAPACITY` control points: the `Spline` value
// type scripts build with `Spline.new`.
//
// A fixed-size value, like `NumberSequence`, so a VM can hold it inline with
// no destructor. Immutable once made: `Make` caches the arc length of every
// segment, which is what turns a distance into a parameter.
//
// Kinds:
//   Linear      straight segments between points
//   CatmullRom  through every point (centripetal, so no cusps or loops)
//   Bezier      cubic: anchor, handle, handle, anchor, handle, handle, ...
//   BSpline     uniform cubic, near the points but not through them
//
// `t` runs 0 to 1 over the whole curve, each segment taking an equal share.
// Distances are arc lengths in the points' units.

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace engine::core {

	inline constexpr size_t SPLINE_CAPACITY = 128;

	enum class SplineKind : uint8_t {
		Linear,
		CatmullRom,
		Bezier,
		BSpline,
	};

	inline constexpr size_t SPLINE_KIND_COUNT = 4;

	std::string_view Describe(SplineKind kind);

	// A curve of one Kind through Count points, with each segment's arc length cached.
	struct Spline {
		SplineKind Kind = SplineKind::CatmullRom;
		// The last point joins back to the first.
		bool Closed = false;
		uint16_t Count = 0;
		std::array<Vector3, SPLINE_CAPACITY> Points{};
		// Arc length from the start to the end of each segment.
		std::array<float, SPLINE_CAPACITY> Lengths{};

		// A spline, or nullopt with `failure` set when the points cannot make
		// one: too few, too many, or a Bezier count that is not anchors and
		// handle pairs (3k + 1 open, 3k closed).
		static std::optional<Spline>
		Make(SplineKind kind, std::span<const Vector3> points, bool closed, const char *&failure);

		size_t SegmentCount() const;

		Vector3 Position(float t) const;

		// The unit direction of travel at t.
		Vector3 Tangent(float t) const;

		float Length() const;

		// The t at `distance` along the curve, clamped to its ends.
		float ParameterAtDistance(float distance) const;

		float DistanceAtParameter(float t) const;

		// The t of the point on the curve nearest `point`.
		float ClosestParameter(const Vector3 &point) const;

		// A frame at t whose look vector is the tangent, turned about it so its
		// up vector is as near `up` as it can be.
		CFrame FrameAt(float t, const Vector3 &up) const;

		bool operator==(const Spline &other) const;
	};

	// One segment of a `CatmullRom` spline, from `from` at `u` 0 to `to` at `u` 1. It depends on these
	// four points only, so a curve too long for one `Spline` can be asked piece by piece. An open end is
	// mirrored: `2 * from - to` before the first point, and the same after the last.
	Vector3 CatmullRomPoint(
		const Vector3 &before, const Vector3 &from, const Vector3 &to, const Vector3 &after, float u
	);
}
