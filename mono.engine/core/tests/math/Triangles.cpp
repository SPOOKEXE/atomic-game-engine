// The closest point in each of a triangle's seven regions, triangles with no
// area, weights both ways, and normal and area.

#include <engine/core/math/Triangles.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.core.math.triangles")
TEST_TIER("fast")

namespace math = engine::core::math;
namespace triangles = engine::core::math::triangles;
using Catch::Approx;
using engine::core::Vector3;
using triangles::Feature;

TEST_CASE("the closest point lands in the right region", "[math][triangles]") {
	const math::Triangle triangle{{0, 0, 0}, {2, 0, 0}, {0, 0, 2}};
	const struct {
		Vector3 From;
		Feature On;
		Vector3 At;
	} rows[] = {
		{{0.5f, 5, 0.5f}, Feature::Face, {0.5f, 0, 0.5f}},
		{{-1, 0, -1}, Feature::A, {0, 0, 0}},
		{{5, 0, -1}, Feature::B, {2, 0, 0}},
		{{-1, 0, 5}, Feature::C, {0, 0, 2}},
		{{1, 0, -3}, Feature::AB, {1, 0, 0}},
		{{-3, 0, 1}, Feature::CA, {0, 0, 1}},
		{{3, 0, 3}, Feature::BC, {1, 0, 1}},
	};
	for (const auto &row : rows) {
		const triangles::Nearest found = triangles::Closest(row.From, triangle);
		CHECK(found.On == row.On);
		CHECK((triangles::Evaluate(triangle, found.Weights) - row.At).Magnitude() < 1e-6f);
		CHECK(found.Weights.A + found.Weights.B + found.Weights.C == Approx(1.0f));
		const int carrying = int(found.Weights.A > 0) + int(found.Weights.B > 0) + int(found.Weights.C > 0);
		CHECK(triangles::CornersOf(found.On) == carrying);
	}
}

TEST_CASE("a triangle with no area still answers with a point on it", "[math][triangles]") {
	const math::Triangle rows[] = {
		{{0, 0, 0}, {1, 0, 0}, {2, 0, 0}},
		{{0, 0, 0}, {0, 0, 0}, {2, 0, 0}},
		{{1, 1, 1}, {1, 1, 1}, {1, 1, 1}},
	};
	for (const math::Triangle &sliver : rows) {
		const Vector3 at = triangles::ClosestPoint({0.5f, 1, 0}, sliver);
		CHECK(std::isfinite(at.X));
		CHECK((at - Vector3{0.5f, 1, 0}).Magnitude() <= Approx(1.1180340f));
		CHECK(triangles::Normal(sliver) == Vector3{});
		CHECK(triangles::Area(sliver) == 0.0f);
		CHECK(triangles::WeightsOf({0.5f, 1, 0}, sliver).A == 1.0f);
	}
}

TEST_CASE("weights, normal and area", "[math][triangles]") {
	const math::Triangle triangle{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
	CHECK(triangles::Normal(triangle) == Vector3{0, 0, 1});
	CHECK(triangles::Area(triangle) == Approx(0.5f));
	const math::Barycentric inside = triangles::WeightsOf({0.25f, 0.5f, 9}, triangle);
	CHECK(inside.A == Approx(0.25f));
	CHECK(inside.B == Approx(0.25f));
	CHECK(inside.C == Approx(0.5f));
	// Not clamped: a point past corner B has a weight above one.
	CHECK(triangles::WeightsOf({2, 0, 0}, triangle).B == Approx(2.0f));
	CHECK(triangles::WeightsOf({2, 0, 0}, triangle).A == Approx(-1.0f));
}
