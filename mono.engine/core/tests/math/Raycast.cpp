// One ray against one shape: entry distance, the normal entered through, the
// limit, an origin inside, and the axes a direction does not move along.

#include <engine/core/math/Raycast.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <numbers>

TEST_SUITE_ID("engine.core.math.raycast")
TEST_TIER("fast")

namespace math = engine::core::math;
namespace raycast = engine::core::math::raycast;
using Catch::Approx;
using engine::core::AABB;
using engine::core::CFrame;
using engine::core::Ray;
using engine::core::Vector3;

namespace {
	const AABB UNIT{{-1, -1, -1}, {1, 1, 1}};
}

TEST_CASE("a box is entered through the face the ray came at", "[math][raycast]") {
	const auto hit = raycast::Box(Ray{{-5, 0, 0}, {1, 0, 0}}, UNIT, 100.0f);
	REQUIRE(hit.Touched);
	CHECK(hit.Distance == 4.0f);
	CHECK(hit.Normal == Vector3{-1, 0, 0});
	CHECK(raycast::Box(Ray{{5, 0, 0}, {-1, 0, 0}}, UNIT, 100.0f).Normal == Vector3{1, 0, 0});

	// Past the limit, behind, beside, and no direction at all.
	CHECK_FALSE(raycast::Box(Ray{{-5, 0, 0}, {1, 0, 0}}, UNIT, 3.9f).Touched);
	CHECK_FALSE(raycast::Box(Ray{{5, 0, 0}, {1, 0, 0}}, UNIT, 100.0f).Touched);
	CHECK_FALSE(raycast::Box(Ray{{-5, 2, 0}, {1, 0, 0}}, UNIT, 100.0f).Touched);
	CHECK_FALSE(raycast::Box(Ray{{0, 0, 0}, {0, 0, 0}}, UNIT, 100.0f).Touched);

	// Inside reports zero, and an origin exactly on a parallel face still hits.
	CHECK(raycast::Box(Ray{{0, 0, 0}, {1, 0, 0}}, UNIT, 100.0f).Distance == 0.0f);
	CHECK(raycast::Box(Ray{{-5, 1, 0}, {1, 0, 0}}, UNIT, 100.0f).Touched);

	// A longer direction measures in multiples of itself.
	CHECK(raycast::Box(Ray{{-5, 0, 0}, {2, 0, 0}}, UNIT, 100.0f).Distance == 2.0f);
}

TEST_CASE("a turned box answers in world space", "[math][raycast]") {
	const math::OrientedBox box{
		CFrame(Vector3{10, 0, 0}) * CFrame::Angles(0, std::numbers::pi_v<float> / 4, 0), {1, 1, 1}
	};
	const auto hit = raycast::Box(Ray{{0, 0, 0.1f}, {1, 0, 0}}, box, 100.0f);
	REQUIRE(hit.Touched);
	CHECK(hit.Distance == Approx(10.0f - std::sqrt(2.0f) + 0.1f));
	CHECK(hit.Normal.Magnitude() == Approx(1.0f));
	CHECK(hit.Normal.X == Approx(-std::sqrt(0.5f)));
}

TEST_CASE("a window keeps the way out and fits a segment", "[math][raycast]") {
	// From x = -4 to x = 4 is a direction of 8 and a limit of 1.
	const auto window = raycast::BoxWindow(Ray{{-4, 0, 0}, {8, 0, 0}}, UNIT, 1.0f);
	REQUIRE(window.Touched);
	CHECK(window.Entry == Approx(0.375f));
	CHECK(window.Exit == Approx(0.625f));
	CHECK_FALSE(raycast::BoxWindow(Ray{{-4, 0, 0}, {2, 0, 0}}, UNIT, 1.0f).Touched);
	CHECK(raycast::BoxWindow(Ray{{0, 0, 0}, {0, 0, 0}}, UNIT, 1.0f).Exit == 1.0f);
}

TEST_CASE("spheres and planes", "[math][raycast]") {
	const math::Sphere sphere{{0, 0, 10}, 2.0f};
	const auto hit = raycast::Sphere(Ray{{0, 0, 0}, {0, 0, 1}}, sphere, 100.0f);
	REQUIRE(hit.Touched);
	CHECK(hit.Distance == Approx(8.0f));
	CHECK(hit.Normal.Z == Approx(-1.0f));
	CHECK_FALSE(raycast::Sphere(Ray{{0, 0, 0}, {0, 0, -1}}, sphere, 100.0f).Touched);
	CHECK_FALSE(raycast::Sphere(Ray{{0, 3, 0}, {0, 0, 1}}, sphere, 100.0f).Touched);
	CHECK_FALSE(raycast::Sphere(Ray{{0, 0, 0}, {0, 0, 1}}, sphere, 7.0f).Touched);
	CHECK(raycast::Sphere(Ray{{0, 0, 10}, {0, 0, 1}}, sphere, 100.0f).Normal == Vector3{0, 0, -1});

	const math::Plane floor{{0, 1, 0}, {0, 1, 0}};
	CHECK(raycast::Plane(Ray{{3, 5, 0}, {0, -1, 0}}, floor, 100.0f) == 4.0f);
	CHECK(raycast::Plane(Ray{{3, -5, 0}, {0, 1, 0}}, floor, 100.0f) == 6.0f);
	CHECK_FALSE(raycast::Plane(Ray{{3, 5, 0}, {0, 1, 0}}, floor, 100.0f));
	CHECK_FALSE(raycast::Plane(Ray{{3, 5, 0}, {0, -1, 0}}, floor, 3.0f));
	CHECK_FALSE(raycast::Plane(Ray{{3, 5, 0}, {1, 0, 0}}, floor, 100.0f));
	CHECK_FALSE(raycast::Plane(Ray{{3, 5, 0}, {1, -1e-4f, 0}}, floor, 1e9f, 1e-3f));
}

TEST_CASE("a triangle has a front, a back and a limit", "[math][raycast]") {
	const math::Triangle triangle{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
	const auto front = raycast::Triangle(Ray{{0.2f, 0.3f, 5}, {0, 0, -1}}, triangle, INFINITY, false);
	REQUIRE(front);
	CHECK(front->Distance == Approx(5.0f));
	CHECK(front->Weights.A == Approx(0.5f));
	CHECK(front->Weights.B == Approx(0.2f));
	CHECK(front->Weights.C == Approx(0.3f));
	const Ray behind{{0.2f, 0.2f, -5}, {0, 0, 1}};
	CHECK_FALSE(raycast::Triangle(behind, triangle, INFINITY, false));
	CHECK(raycast::Triangle(behind, triangle, INFINITY, true));
	CHECK_FALSE(raycast::Triangle(behind, triangle, 4.0f, true));
	CHECK_FALSE(raycast::Triangle(Ray{{0.2f, 0.2f, -5}, {0, 0, -1}}, triangle, INFINITY, true));
	// The line crosses it behind the origin, and one along the surface never does.
	CHECK(raycast::TriangleLine(Ray{{0.2f, 0.2f, -5}, {0, 0, -1}}, triangle, 1e-9f, true)->Distance < 0.0f);
	CHECK_FALSE(raycast::TriangleLine(Ray{{-1, 0.2f, 0}, {1, 0, 0}}, triangle, 1e-9f, true));
}

TEST_CASE("a quad answers with its own coordinates from either half", "[math][raycast]") {
	const math::Quad quad{{0, 0, 0}, {2, 0, 0}, {2, 4, 0}, {0, 4, 0}};
	for (const auto &[u, v] : {std::pair{0.75f, 0.25f}, std::pair{0.25f, 0.75f}, std::pair{0.5f, 0.5f}}) {
		const auto hit = raycast::Quad(Ray{{u * 2, v * 4, 3}, {0, 0, -1}}, quad, 100.0f, false);
		REQUIRE(hit);
		CHECK(hit->Distance == Approx(3.0f));
		CHECK(hit->U == Approx(u));
		CHECK(hit->V == Approx(v));
	}
	CHECK_FALSE(raycast::Quad(Ray{{2.1f, 1, 3}, {0, 0, -1}}, quad, 100.0f, true));
}
