// See `engine/core/types/Spline.hpp`.

#include <engine/core/types/Spline.hpp>

#include <algorithm>
#include <cmath>

namespace engine::core {

	namespace {
		// Samples per segment for arc length and for the coarse closest search.
		constexpr int SAMPLES = 32;

		size_t Wrap(long index, size_t count) {
			const long n = long(count);
			return size_t(((index % n) + n) % n);
		}

		// Barry and Goldman's pyramid for a centripetal Catmull-Rom segment.
		Vector3
		CatmullRom(const Vector3 &p0, const Vector3 &p1, const Vector3 &p2, const Vector3 &p3, float u) {
			auto knot = [](float t, const Vector3 &a, const Vector3 &b) {
				return t + std::max(std::sqrt(std::sqrt((b - a).MagnitudeSquared())), 1e-4f);
			};
			const float t0 = 0.0f, t1 = knot(t0, p0, p1), t2 = knot(t1, p1, p2), t3 = knot(t2, p2, p3);
			const float t = t1 + (t2 - t1) * u;
			auto lerp = [](const Vector3 &a, const Vector3 &b, float ta, float tb, float x) {
				return a * ((tb - x) / (tb - ta)) + b * ((x - ta) / (tb - ta));
			};
			const Vector3 a1 = lerp(p0, p1, t0, t1, t), a2 = lerp(p1, p2, t1, t2, t),
						  a3 = lerp(p2, p3, t2, t3, t);
			const Vector3 b1 = lerp(a1, a2, t0, t2, t), b2 = lerp(a2, a3, t1, t3, t);
			return lerp(b1, b2, t1, t2, t);
		}

		Vector3 Bezier(const Vector3 &p0, const Vector3 &p1, const Vector3 &p2, const Vector3 &p3, float u) {
			const float v = 1.0f - u;
			return p0 * (v * v * v) + p1 * (3 * v * v * u) + p2 * (3 * v * u * u) + p3 * (u * u * u);
		}

		Vector3 BSpline(const Vector3 &p0, const Vector3 &p1, const Vector3 &p2, const Vector3 &p3, float u) {
			const float u2 = u * u, u3 = u2 * u;
			return (p0 * ((1 - u) * (1 - u) * (1 - u)) + p1 * (3 * u3 - 6 * u2 + 4) +
					p2 * (-3 * u3 + 3 * u2 + 3 * u + 1) + p3 * u3) /
				   6.0f;
		}

		float Distance(const Vector3 &a, const Vector3 &b) {
			return std::sqrt((a - b).MagnitudeSquared());
		}
	}

	std::string_view Describe(SplineKind kind) {
		switch (kind) {
		case SplineKind::Linear:
			return "Linear";
		case SplineKind::CatmullRom:
			return "CatmullRom";
		case SplineKind::Bezier:
			return "Bezier";
		case SplineKind::BSpline:
			return "BSpline";
		}
		return "CatmullRom";
	}

	std::optional<Spline>
	Spline::Make(SplineKind kind, std::span<const Vector3> points, bool closed, const char *&failure) {
		const size_t n = points.size();
		if (n > SPLINE_CAPACITY) {
			failure = "a spline holds at most 128 points";
			return std::nullopt;
		}
		if (kind == SplineKind::Bezier) {
			if (closed ? (n < 3 || n % 3 != 0) : (n < 4 || (n - 1) % 3 != 0)) {
				failure = closed
							  ? "a closed Bezier spline needs 3k points: anchor, handle, handle"
							  : "an open Bezier spline needs 3k + 1 points: anchors with two handles between";
				return std::nullopt;
			}
		} else if (n < 2) {
			failure = "a spline needs at least 2 points";
			return std::nullopt;
		}
		for (const Vector3 &point : points) {
			if (!std::isfinite(point.X) || !std::isfinite(point.Y) || !std::isfinite(point.Z)) {
				failure = "a spline point is not finite";
				return std::nullopt;
			}
		}
		Spline spline;
		spline.Kind = kind;
		spline.Closed = closed;
		spline.Count = uint16_t(n);
		std::copy(points.begin(), points.end(), spline.Points.begin());
		float total = 0.0f;
		const size_t segments = spline.SegmentCount();
		for (size_t s = 0; s < segments; ++s) {
			Vector3 previous = spline.Position(float(s) / float(segments));
			for (int k = 1; k <= SAMPLES; ++k) {
				const Vector3 next = spline.Position((float(s) + float(k) / SAMPLES) / float(segments));
				total += Distance(previous, next);
				previous = next;
			}
			spline.Lengths[s] = total;
		}
		return spline;
	}

	size_t Spline::SegmentCount() const {
		if (Kind == SplineKind::Bezier) return Closed ? Count / 3 : (Count - 1) / 3;
		return Closed ? Count : Count - 1u;
	}

	Vector3 Spline::Position(float t) const {
		const size_t segments = SegmentCount();
		if (segments == 0) return Count > 0 ? Points[0] : Vector3();
		const float scaled = std::clamp(t, 0.0f, 1.0f) * float(segments);
		const size_t s = std::min(size_t(scaled), segments - 1);
		const float u = scaled - float(s);
		auto at = [&](long index) -> Vector3 {
			if (Closed) return Points[Wrap(index, Count)];
			// Open ends are extended by reflection, so the curve meets them.
			if (index < 0) return Points[0] * 2.0f - Points[1];
			if (index >= long(Count)) return Points[Count - 1] * 2.0f - Points[Count - 2];
			return Points[size_t(index)];
		};
		const long i = long(s);
		switch (Kind) {
		case SplineKind::Linear:
			return at(i) * (1.0f - u) + at(i + 1) * u;
		case SplineKind::CatmullRom:
			return CatmullRom(at(i - 1), at(i), at(i + 1), at(i + 2), u);
		case SplineKind::Bezier:
			return Bezier(at(3 * i), at(3 * i + 1), at(3 * i + 2), at(3 * i + 3), u);
		case SplineKind::BSpline: {
			auto clamped = [&](long index) {
				return Closed ? Points[Wrap(index, Count)]
							  : Points[size_t(std::clamp(index, 0L, long(Count) - 1))];
			};
			return BSpline(clamped(i - 1), clamped(i), clamped(i + 1), clamped(i + 2), u);
		}
		}
		return Points[0];
	}

	Vector3 Spline::Tangent(float t) const {
		const float h = 1e-3f / float(std::max<size_t>(1, SegmentCount()));
		const float a = std::clamp(t - h, 0.0f, 1.0f), b = std::clamp(t + h, 0.0f, 1.0f);
		const Vector3 d = Position(b) - Position(a);
		const float length = std::sqrt(d.MagnitudeSquared());
		if (length > 1e-12f) return d / length;
		const Vector3 chord = Points[Count - 1] - Points[0];
		const float chordLength = std::sqrt(chord.MagnitudeSquared());
		return chordLength > 0.0f ? chord / chordLength : Vector3(0, 0, -1);
	}

	float Spline::Length() const {
		const size_t segments = SegmentCount();
		return segments == 0 ? 0.0f : Lengths[segments - 1];
	}

	float Spline::ParameterAtDistance(float distance) const {
		const size_t segments = SegmentCount();
		if (segments == 0 || Length() <= 0.0f) return 0.0f;
		distance = std::clamp(distance, 0.0f, Length());
		const size_t s = size_t(
			std::lower_bound(Lengths.begin(), Lengths.begin() + long(segments), distance) - Lengths.begin()
		);
		const size_t segment = std::min(s, segments - 1);
		float walked = segment == 0 ? 0.0f : Lengths[segment - 1];
		Vector3 previous = Position(float(segment) / float(segments));
		for (int k = 1; k <= SAMPLES; ++k) {
			const float t = (float(segment) + float(k) / SAMPLES) / float(segments);
			const Vector3 next = Position(t);
			const float step = Distance(previous, next);
			if (walked + step >= distance) {
				const float f = step > 0.0f ? (distance - walked) / step : 0.0f;
				return t - (1.0f - f) / (SAMPLES * float(segments));
			}
			walked += step;
			previous = next;
		}
		return (float(segment) + 1.0f) / float(segments);
	}

	float Spline::DistanceAtParameter(float t) const {
		const size_t segments = SegmentCount();
		if (segments == 0) return 0.0f;
		t = std::clamp(t, 0.0f, 1.0f);
		const float scaled = t * float(segments);
		const size_t segment = std::min(size_t(scaled), segments - 1);
		float walked = segment == 0 ? 0.0f : Lengths[segment - 1];
		const float start = float(segment) / float(segments);
		Vector3 previous = Position(start);
		const int steps = std::max(1, int(std::ceil((t - start) * float(segments) * SAMPLES)));
		for (int k = 1; k <= steps; ++k) {
			const Vector3 next = Position(start + (t - start) * float(k) / float(steps));
			walked += Distance(previous, next);
			previous = next;
		}
		return walked;
	}

	float Spline::ClosestParameter(const Vector3 &point) const {
		const size_t segments = SegmentCount();
		if (segments == 0) return 0.0f;
		const int samples = int(segments) * SAMPLES;
		int best = 0;
		float bestDistance = INFINITY;
		for (int k = 0; k <= samples; ++k) {
			const float d = (Position(float(k) / float(samples)) - point).MagnitudeSquared();
			if (d < bestDistance) {
				bestDistance = d;
				best = k;
			}
		}
		// Golden-section refinement inside the neighbouring samples.
		float low = float(std::max(0, best - 1)) / float(samples),
			  high = float(std::min(samples, best + 1)) / float(samples);
		const float ratio = 0.618033988f;
		for (int iteration = 0; iteration < 30; ++iteration) {
			const float a = high - (high - low) * ratio, b = low + (high - low) * ratio;
			if ((Position(a) - point).MagnitudeSquared() < (Position(b) - point).MagnitudeSquared())
				high = b;
			else
				low = a;
		}
		return (low + high) * 0.5f;
	}

	CFrame Spline::FrameAt(float t, const Vector3 &up) const {
		const Vector3 look = Tangent(t);
		Vector3 right = look.Cross(up);
		if (right.MagnitudeSquared() < 1e-10f)
			right = look.Cross(std::abs(look.Y) < 0.9f ? Vector3(0, 1, 0) : Vector3(1, 0, 0));
		right = right / std::sqrt(right.MagnitudeSquared());
		return CFrame::FromMatrix(Position(t), right, right.Cross(look));
	}

	bool Spline::operator==(const Spline &other) const {
		return Kind == other.Kind && Closed == other.Closed && Count == other.Count &&
			   std::equal(Points.begin(), Points.begin() + Count, other.Points.begin());
	}
}
