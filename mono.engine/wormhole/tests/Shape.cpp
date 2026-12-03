#include <engine/testing/Suite.hpp>
#include <engine/wormhole/Shape.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>

TEST_SUITE_ID("engine.wormhole.shape")

using namespace engine::wormhole;

TEST_CASE("Flat sheets and the throat wall are the surface for every shape") {
	// A point on each shape's surface along +X, where the wall is.
	const std::array<std::pair<WormholeShape, double>, 6> shapes{{
		{{.Kind = ShapeKind::Sphere, .Size = {1.0, 0.0, 0.0}}, 1.0},
		{{.Kind = ShapeKind::Disc, .Size = {1.0, 0.0, 0.05}}, 1.05},
		{{.Kind = ShapeKind::Box, .Size = {0.8, 0.6, 0.1}}, 0.8},
		{{.Kind = ShapeKind::Prism, .Size = {0.8, 0.0, 0.1}}, 0.0},
		{{.Kind = ShapeKind::Torus, .Size = {1.0, 0.3, 0.0}}, 1.3},
		{{.Kind = ShapeKind::Cylinder, .Size = {0.7, 0.0, 0.4}}, 0.7},
	}};
	for (const auto &[shape, wallX] : shapes) {
		CAPTURE(static_cast<int>(shape.Kind));
		const double depth = EffectiveDepth(shape);
		const double far = 2.0 * BoundingRadius(shape);
		CHECK(SurfaceDistance(shape, {far, 0.0, 0.0, -depth}) == 0.0);
		CHECK(SurfaceDistance(shape, {far, 0.0, 0.0, depth}) == 0.0);
		CHECK(SideOf({far, 0.0, 0.0, -depth}) == MouthSide::A);
		CHECK(SideOf({far, 0.0, 0.0, depth}) == MouthSide::B);
		if (shape.Kind != ShapeKind::Prism) {
			CHECK(std::abs(SurfaceDistance(shape, {wallX, 0.0, 0.0, 0.0})) < 1e-12);
		}
		// Between the sheets, off the wall, is not the surface.
		CHECK(SurfaceDistance(shape, {far, 0.0, 0.0, 0.0}) > 0.0);
	}
}

TEST_CASE("Squash scales the throat waist and leaves the rims alone") {
	WormholeShape shape{.Kind = ShapeKind::Sphere, .Size = {1.0, 1.0, 1.0}, .Depth = 0.5, .Squash = 0.5};
	CHECK(SquashScale(shape, 0.0) == 0.5);
	CHECK(SquashScale(shape, 0.5) == 1.0);
	CHECK(SquashScale(shape, -0.5) == 1.0);
	CHECK(std::abs(SurfaceDistance(shape, {0.5, 0.0, 0.0, 0.0})) < 1e-12);
	shape.Squash = 1.5;
	CHECK(std::abs(SurfaceDistance(shape, {1.5, 0.0, 0.0, 0.0})) < 1e-12);
}

TEST_CASE("Depth and lengths are floored at 1 mm and softness at depth") {
	const WormholeShape shape{
		.Kind = ShapeKind::Sphere, .Size = {1.0, 1.0, 1.0}, .Depth = 0.0, .Softness = 0.5
	};
	CHECK(EffectiveDepth(shape) == MINIMUM_LENGTH);
	CHECK(EffectiveSoftness(shape) == MINIMUM_LENGTH);
	CHECK(FeatureLength(shape) == MINIMUM_LENGTH);
}
