// Distance to a straight box, and a turned box's closest point, containment and
// bound.

#include <engine/core/math/Boxes.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <numbers>

TEST_SUITE_ID("engine.core.math.boxes")
TEST_TIER("fast")

namespace math = engine::core::math;
namespace boxes = engine::core::math::boxes;
using Catch::Approx;
using engine::core::AABB;
using engine::core::CFrame;
using engine::core::Vector3;

TEST_CASE("boxes", "[math][boxes]") {
	const AABB box{{-1, -1, -1}, {1, 1, 1}};
	CHECK(boxes::DistanceSquared({0.5f, 0, 0}, box) == 0.0f);
	CHECK(boxes::DistanceSquared({3, 0, 0}, box) == 4.0f);
	CHECK(boxes::DistanceSquared({3, -4, 2}, box) == 4.0f + 9.0f + 1.0f);

	const math::OrientedBox turned{
		CFrame(Vector3{10, 0, 0}) * CFrame::Angles(0, std::numbers::pi_v<float> / 4, 0), {1, 2, 1}
	};
	const float corner = std::sqrt(2.0f);
	CHECK(boxes::Contains(turned, {10 + corner - 0.01f, 0, 0}));
	CHECK_FALSE(boxes::Contains(turned, {11, 0, 1}));
	CHECK(boxes::Closest({10.2f, 1, 0.1f}, turned) == Vector3{10.2f, 1, 0.1f});
	const Vector3 at = boxes::Closest({20, 5, 0}, turned);
	CHECK(at.X == Approx(10 + corner));
	CHECK(at.Y == Approx(2.0f));
	CHECK(boxes::Bounds(turned).Maximum.X == Approx(10 + corner));
	CHECK(boxes::Bounds(turned).Minimum.Y == Approx(-2.0f));
}
