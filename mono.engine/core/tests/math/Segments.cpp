// Closest points on segments, between two, against a ray and along a line, with
// the single points, the parallel pairs and the clamped ends.

#include <engine/core/math/Segments.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.core.math.segments")
TEST_TIER("fast")

namespace math = engine::core::math;
namespace segments = engine::core::math::segments;
using Catch::Approx;
using engine::core::Ray;
using engine::core::Vector3;

TEST_CASE("a point against a segment", "[math][segments]") {
	const math::Segment segment{{0, 0, 0}, {4, 0, 0}};
	CHECK(segments::Closest({1, 5, 0}, segment) == 0.25f);
	CHECK(segments::Closest({-3, 0, 0}, segment) == 0.0f);
	CHECK(segments::Closest({9, 0, 0}, segment) == 1.0f);
	CHECK(segments::Closest({9, 0, 0}, {{1, 1, 1}, {1, 1, 1}}) == 0.0f);
	CHECK(segments::PointAt(segment, 0.25f) == Vector3{1, 0, 0});
}

TEST_CASE("two segments", "[math][segments]") {
	const math::Segment across{{0, 0, 0}, {4, 0, 0}}, above{{1, 2, -1}, {1, 2, 1}};
	const segments::Pair crossed = segments::ClosestBetween(across, above);
	CHECK(crossed.First == Approx(0.25f));
	CHECK(crossed.Second == Approx(0.5f));

	// The second runs out before the crossing, so the first is solved again.
	const segments::Pair ended = segments::ClosestBetween(across, {{3, 1, 1}, {2, 1, 3}});
	CHECK(ended.Second == 0.0f);
	CHECK(ended.First == Approx(0.75f));

	const math::Segment point{{2, 1, 0}, {2, 1, 0}};
	CHECK(segments::ClosestBetween(point, across).Second == Approx(0.5f));
	CHECK(segments::ClosestBetween(across, point).First == Approx(0.5f));
	CHECK(segments::ClosestBetween(point, point).First == 0.0f);
	const segments::Pair parallel = segments::ClosestBetween(across, {{1, 1, 0}, {3, 1, 0}});
	CHECK(parallel.First == Approx(0.25f));
	CHECK(parallel.Second == 0.0f);
}

TEST_CASE("a ray against a segment and a line", "[math][segments]") {
	const math::Segment segment{{-1, 0, 5}, {1, 0, 5}};
	const auto pair = segments::ClosestToRay(Ray{{0.5f, 2, 0}, {0, 0, 1}}, segment);
	REQUIRE(pair);
	CHECK(pair->Distance == Approx(5.0f));
	CHECK(pair->Along == Approx(0.75f));
	CHECK(pair->GapSquared == Approx(4.0f));
	// Behind the ray the nearest place is its start.
	CHECK(segments::ClosestToRay(Ray{{0, 0, 9}, {0, 0, 1}}, segment)->Distance == 0.0f);
	CHECK_FALSE(segments::ClosestToRay(Ray{}, segment));
	CHECK_FALSE(segments::ClosestToRay(Ray{{0, 0, 0}, {0, 0, 1}}, {{1, 1, 1}, {1, 1, 1}}));

	CHECK(*segments::ClosestOnLine({0, 0, 5}, {1, 0, 0}, Ray{{3, 2, 0}, {0, 0, 1}}) == Approx(3.0f));
	CHECK_FALSE(segments::ClosestOnLine({0, 0, 5}, {0, 0, 1}, Ray{{3, 2, 0}, {0, 0, 1}}));
}
