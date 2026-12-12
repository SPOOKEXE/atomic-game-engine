#include <engine/testing/Suite.hpp>
#include <engine/wormhole/March.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

TEST_SUITE_ID("engine.wormhole.march")
TEST_DEPENDS("engine.wormhole.shape")

using namespace engine::wormhole;

namespace {

	double AngleDegrees(Double3 a, Double3 b) {
		const Double3 u = a.Unit();
		const Double3 v = b.Unit();
		const Double3 cross{u.Y * v.Z - u.Z * v.Y, u.Z * v.X - u.X * v.Z, u.X * v.Y - u.Y * v.X};
		return std::atan2(cross.Length(), u.Dot(v)) * 180.0 / std::numbers::pi;
	}

	WormholeShape Sphere(double depth, double softness) {
		return {.Kind = ShapeKind::Sphere, .Size = {1.0, 1.0, 1.0}, .Depth = depth, .Softness = softness};
	}

	// Distance from a point to the line through `origin` along `direction`.
	double LineDistance(Double3 point, Double3 origin, Double3 direction) {
		const Double3 offset = point - origin;
		const Double3 unit = direction.Unit();
		return (offset - unit * offset.Dot(unit)).Length();
	}

	bool Finite(const MarchExit &exit) {
		return std::isfinite(exit.Position.Dot(exit.Position)) &&
			   std::isfinite(exit.Direction.Dot(exit.Direction)) && std::isfinite(exit.PathLength);
	}

}

TEST_CASE("A ray that misses the lens bounds or the mouth leaves unchanged") {
	const WormholeShape shape = Sphere(0.5, 0.1);
	const double lens = 3.0 * BoundingRadius(shape);

	const WormholeRay outside{MouthSide::A, {0.0, lens + 1.0, -10.0}, {0.0, 0.0, 1.0}};
	const MarchExit missed = March(shape, lens, outside, RenderSettings(shape));
	CHECK_FALSE(missed.Lost);
	CHECK(missed.Steps == 0);
	CHECK(missed.Side == MouthSide::A);
	CHECK(AngleDegrees(missed.Direction, outside.Direction) == 0.0);

	// Inside the lens but past the rim blend: flat space, so straight.
	const WormholeRay inside{MouthSide::B, {0.0, 2.0, -10.0}, {0.0, 0.0, 1.0}};
	const MarchExit passed = March(shape, lens, inside, ReferenceSettings(shape));
	CHECK_FALSE(passed.Lost);
	CHECK(passed.Steps > 0);
	CHECK(passed.Side == MouthSide::B);
	CHECK(AngleDegrees(passed.Direction, inside.Direction) < 1e-10);
	CHECK(LineDistance(passed.Position, inside.Origin, inside.Direction) < 1e-12);
}

TEST_CASE("A to B and back again returns the starting ray") {
	// Fixed steps make the march reversible up to root-finding rounding (see
	// March.hpp). Rounding of about 1e-16 per step over a few thousand steps,
	// amplified by the throat's divergence of nearby geodesics, stays under
	// 1e-9: that bound is the claim, not a discretisation error.
	const std::array<WormholeShape, 3> shapes{
		Sphere(0.4, 0.15),
		WormholeShape{.Kind = ShapeKind::Box, .Size = {0.8, 0.6, 0.3}, .Depth = 0.3, .Softness = 0.1},
		WormholeShape{.Kind = ShapeKind::Torus, .Size = {1.0, 0.35, 0.0}, .Depth = 0.3, .Softness = 0.1},
	};
	for (const WormholeShape &shape : shapes) {
		CAPTURE(static_cast<int>(shape.Kind));
		const double lens = 3.0 * BoundingRadius(shape);
		const MarchSettings settings = FixedStepSettings(0.004, 1'000'000);
		const Double3 aim =
			shape.Kind == ShapeKind::Torus ? Double3{0.95, 0.15, 0.0} : Double3{0.25, 0.15, 0.0};
		const WormholeRay start{MouthSide::A, {aim.X, aim.Y, lens + 0.7}, Double3{-0.05, 0.02, -1.0}.Unit()};
		const MarchExit there = March(shape, lens, start, settings);
		REQUIRE_FALSE(there.Lost);
		CHECK(there.Side == MouthSide::B);
		const MarchExit back = March(shape, lens, {there.Side, there.Position, -there.Direction}, settings);
		REQUIRE_FALSE(back.Lost);
		CHECK(back.Side == MouthSide::A);
		const double angle = AngleDegrees(back.Direction, -start.Direction) * std::numbers::pi / 180.0;
		const double offset = LineDistance(back.Position, start.Origin, start.Direction);
		CAPTURE(there.Steps, angle, offset);
		CHECK(angle < 1e-9);
		CHECK(offset < 1e-9);
	}
}

TEST_CASE("A ray straight through the centre exits on the axis for every shape") {
	const std::array<WormholeShape, 6> shapes{
		Sphere(0.3, 0.05),
		WormholeShape{.Kind = ShapeKind::Disc, .Size = {1.0, 0.0, 0.05}, .Depth = 0.3, .Softness = 0.05},
		WormholeShape{.Kind = ShapeKind::Box, .Size = {0.8, 0.6, 0.1}, .Depth = 0.3, .Softness = 0.05},
		WormholeShape{.Kind = ShapeKind::Prism, .Size = {0.8, 0.0, 0.1}, .Depth = 0.3, .Softness = 0.05},
		WormholeShape{.Kind = ShapeKind::Torus, .Size = {1.0, 0.3, 0.0}, .Depth = 0.3, .Softness = 0.05},
		WormholeShape{.Kind = ShapeKind::Cylinder, .Size = {0.7, 0.0, 0.4}, .Depth = 0.3, .Softness = 0.05},
	};
	for (const WormholeShape &shape : shapes) {
		CAPTURE(static_cast<int>(shape.Kind));
		const double lens = 3.0 * BoundingRadius(shape);
		const WormholeRay ray{MouthSide::A, {0.0, 0.0, lens + 1.0}, {0.0, 0.0, -1.0}};
		for (const MarchSettings &settings : {RenderSettings(shape), ReferenceSettings(shape)}) {
			const MarchExit exit = March(shape, lens, ray, settings);
			REQUIRE_FALSE(exit.Lost);
			CHECK(std::hypot(exit.Position.X, exit.Position.Y) < 1e-9);
			CHECK(std::hypot(exit.Direction.X, exit.Direction.Y) < 1e-9);
			// The torus hole is flat space; every other shape takes the ray through
			// and out of the same face on side B.
			if (shape.Kind == ShapeKind::Torus) {
				CHECK(exit.Side == MouthSide::A);
				CHECK(exit.Direction.Z < 0.0);
			} else {
				CHECK(exit.Side == MouthSide::B);
				CHECK(exit.Direction.Z > 0.0);
			}
		}
	}
}

TEST_CASE("Speed and step length are exact along a march") {
	const WormholeShape shape = Sphere(0.4, 0.15);
	const double lens = 3.0 * BoundingRadius(shape);
	MarchSettings settings = ReferenceSettings(shape);
	settings.RecordTrace = true;
	const WormholeRay ray{MouthSide::A, {0.0, 0.6, lens}, Double3{0.1, 0.0, -1.0}.Unit()};
	const std::optional<SurfaceState> start = PlaceOnSide(shape, ray.Side, ray.Origin, ray.Direction);
	REQUIRE(start);
	const MarchExit exit = MarchFrom(shape, lens, *start, settings);
	REQUIRE_FALSE(exit.Lost);
	REQUIRE(exit.Trace.size() > 100);
	double chords = 0.0;
	double worstSpeed = 0.0;
	double worstNormal = 0.0;
	double worstField = 0.0;
	Double4 previous = start->Position;
	for (const SurfaceState &state : exit.Trace) {
		chords += (state.Position - previous).Length();
		previous = state.Position;
		worstSpeed = std::max(worstSpeed, std::abs(state.Direction.Length() - 1.0));
		worstNormal =
			std::max(worstNormal, std::abs(state.Direction.Dot(SurfaceNormal(shape, state.Position))));
		worstField = std::max(worstField, std::abs(SurfaceDistance(shape, state.Position)));
	}
	// Adaptive marches finish the last flat run in one straight move.
	chords += (exit.Position - previous.Spatial()).Length();
	CAPTURE(worstSpeed, worstNormal, worstField, chords, exit.PathLength);
	CHECK(worstSpeed < 1e-14);
	CHECK(worstNormal < 1e-12);
	CHECK(worstField < 1e-12);
	CHECK(std::abs(chords - exit.PathLength) < 1e-10 * exit.PathLength);
}

TEST_CASE("Tiny throats from 1 m to 1 mm keep their side and converge on the thin limit") {
	// As depth and softness go to zero a sphere mouth becomes a mirror that hands
	// the ray to side B: the exit direction is the entry direction reflected in
	// the sphere's tangent plane at the hit point.
	const Double3 origin{0.0, 0.5, 4.0};
	const Double3 direction{0.0, 0.0, -1.0};
	const Double3 hit{0.0, 0.5, std::sqrt(1.0 - 0.25)};
	const Double3 normal = hit.Unit();
	const Double3 mirrored = direction - normal * (2.0 * direction.Dot(normal));
	for (double depth = 1.0; depth >= 0.999e-3; depth /= std::sqrt(10.0)) {
		const WormholeShape shape = Sphere(depth, 0.5 * depth);
		const double lens = 3.0 * BoundingRadius(shape);
		CAPTURE(depth);
		for (const MarchSettings &settings : {ReferenceSettings(shape), RenderSettings(shape)}) {
			const MarchExit centre = March(shape, lens, {MouthSide::A, {0.0, 0.0, 4.0}, direction}, settings);
			const MarchExit oblique = March(shape, lens, {MouthSide::A, origin, direction}, settings);
			const MarchExit outside =
				March(shape, lens, {MouthSide::A, {0.0, 1.0 + depth + 0.01, 4.0}, direction}, settings);
			const double mirrorError = AngleDegrees(oblique.Direction, mirrored);
			CAPTURE(centre.Steps, oblique.Steps, outside.Steps, mirrorError);
			for (const MarchExit *exit : {&centre, &oblique, &outside}) {
				CHECK(Finite(*exit));
				CHECK_FALSE(exit->Lost);
			}
			CHECK(centre.Side == MouthSide::B);
			CHECK(oblique.Side == MouthSide::B);
			CHECK(outside.Side == MouthSide::A);
			// Measured: about 53 degrees per metre of depth at both step settings
			// (0.054 degrees at 1 mm), so the error shrinks with the throat.
			CHECK(mirrorError <= 60.0 * depth);
		}
	}
}

TEST_CASE("Exit direction moves continuously with squash and softness") {
	const WormholeRay ray{MouthSide::A, {0.0, 0.3, 4.0}, {0.0, 0.0, -1.0}};
	const auto sweep = [&](const char *name, auto make) {
		Double3 previous;
		double worst = 0.0;
		for (int index = 0; index <= 40; ++index) {
			const WormholeShape shape = make(index / 40.0);
			const MarchExit exit = March(shape, 3.0 * BoundingRadius(shape), ray, ReferenceSettings(shape));
			REQUIRE_FALSE(exit.Lost);
			CHECK(exit.Side == MouthSide::B);
			if (index > 0) {
				worst = std::max(worst, AngleDegrees(previous, exit.Direction));
			}
			previous = exit.Direction;
		}
		CAPTURE(name, worst);
		// Measured 3.5 degrees per 1/40 of the squash sweep at the capped depth.
		CHECK(worst < 4.0);
	};
	sweep("squash", [](double t) {
		WormholeShape shape = Sphere(0.25, 0.1);
		shape.Squash = 0.6 + 0.8 * t;
		return shape;
	});
	sweep("softness", [](double t) { return Sphere(0.25, 0.001 + 0.249 * t); });
}
