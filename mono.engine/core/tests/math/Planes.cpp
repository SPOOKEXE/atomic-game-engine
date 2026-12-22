// Which side of a plane a point is on, how far, and the point below it.

#include <engine/core/math/Planes.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.core.math.planes")
TEST_TIER("fast")

namespace math = engine::core::math;
namespace planes = engine::core::math::planes;
using Catch::Approx;
using engine::core::Vector3;

TEST_CASE("planes", "[math][planes]") {
	const math::Plane plane = planes::Through({{0, 1, 0}, {0, 1, 1}, {1, 1, 0}});
	CHECK(plane.Normal == Vector3{0, 1, 0});
	CHECK(planes::Distance({5, 4, 5}, plane) == Approx(3.0f));
	CHECK(planes::Distance({5, -1, 5}, plane) == Approx(-2.0f));
	CHECK(planes::Closest({5, 4, 6}, plane) == Vector3{5, 1, 6});
	CHECK(planes::Through({{0, 0, 0}, {1, 0, 0}, {2, 0, 0}}).Normal == Vector3{});
}
