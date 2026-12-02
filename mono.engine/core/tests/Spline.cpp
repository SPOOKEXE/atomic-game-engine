// `core::Spline`: each kind passes through (or near) its points as it says,
// arc length agrees with a fine polyline, distance and parameter invert each
// other, and the closest point and frame are where they should be.

#include <engine/core/types/Spline.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>

TEST_SUITE_ID("engine.core.spline")
TEST_TIER("fast")

using Catch::Approx;
using engine::core::Spline;
using engine::core::SplineKind;
using engine::core::Vector3;

namespace {
	Spline Make(SplineKind kind, std::vector<Vector3> points, bool closed = false) {
		const char *failure = nullptr;
		auto spline = Spline::Make(kind, points, closed, failure);
		REQUIRE(spline);
		return *spline;
	}

	float Distance(const Vector3 &a, const Vector3 &b) {
		return std::sqrt((a - b).MagnitudeSquared());
	}
}

TEST_CASE("linear and Catmull-Rom splines pass through every point", "[spline]") {
	const std::vector<Vector3> points{{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {3, 1, 2}};
	for (const SplineKind kind : {SplineKind::Linear, SplineKind::CatmullRom}) {
		const Spline spline = Make(kind, points);
		REQUIRE(spline.SegmentCount() == 3);
		for (size_t i = 0; i < points.size(); ++i)
			CHECK(Distance(spline.Position(float(i) / 3.0f), points[i]) < 1e-4f);
	}
	const Spline straight = Make(SplineKind::Linear, {{0, 0, 0}, {3, 4, 0}});
	CHECK(straight.Length() == Approx(5).margin(1e-4));
}

TEST_CASE("a Bezier spline meets its anchors and not its handles", "[spline]") {
	const Spline spline = Make(SplineKind::Bezier, {{0, 0, 0}, {0, 1, 0}, {1, 1, 0}, {1, 0, 0}});
	CHECK(Distance(spline.Position(0), Vector3(0, 0, 0)) < 1e-6f);
	CHECK(Distance(spline.Position(1), Vector3(1, 0, 0)) < 1e-6f);
	CHECK(spline.Position(0.5f).Y == Approx(0.75f));
	const char *failure = nullptr;
	const std::vector<Vector3> five(5);
	CHECK_FALSE(Spline::Make(SplineKind::Bezier, five, false, failure));
	CHECK(failure != nullptr);
}

TEST_CASE("arc length matches a fine polyline and inverts to a parameter", "[spline]") {
	const Spline spline = Make(SplineKind::CatmullRom, {{0, 0, 0}, {2, 1, 0}, {4, 0, 1}, {6, 2, 0}});
	float walked = 0;
	Vector3 previous = spline.Position(0);
	for (int i = 1; i <= 20000; ++i) {
		const Vector3 next = spline.Position(float(i) / 20000.0f);
		walked += Distance(previous, next);
		previous = next;
	}
	CHECK(spline.Length() == Approx(walked).epsilon(1e-3));
	for (const float d : {0.0f, 1.0f, 3.3f, spline.Length()}) {
		const float t = spline.ParameterAtDistance(d);
		CHECK(spline.DistanceAtParameter(t) == Approx(d).margin(spline.Length() * 2e-3f));
	}
}

TEST_CASE("the closest parameter finds the nearest point on a closed loop", "[spline]") {
	const Spline loop = Make(SplineKind::CatmullRom, {{1, 0, 0}, {0, 0, 1}, {-1, 0, 0}, {0, 0, -1}}, true);
	CHECK(loop.SegmentCount() == 4);
	CHECK(Distance(loop.Position(1), loop.Position(0)) < 1e-4f);
	const float t = loop.ClosestParameter(Vector3(-5, 0, 0));
	CHECK(Distance(loop.Position(t), Vector3(-1, 0, 0)) < 1e-2f);
}

TEST_CASE("a frame looks along the curve with its up near the hint", "[spline]") {
	const Spline spline = Make(SplineKind::Linear, {{0, 0, 0}, {10, 0, 0}});
	const auto frame = spline.FrameAt(0.5f, Vector3(0, 1, 0));
	CHECK(frame.LookVector().X == Approx(1).margin(1e-4));
	CHECK(frame.UpVector().Y == Approx(1).margin(1e-4));
	CHECK(frame.Position.X == Approx(5));
}
