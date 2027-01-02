#include <engine/testing/Suite.hpp>
#include <engine/wormhole/LensTable.hpp>
#include <engine/wormhole/Traverse.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>

TEST_SUITE_ID("engine.wormhole.extremes")
TEST_DEPENDS("engine.wormhole.rider")

using namespace engine::wormhole;

namespace {
	constexpr double NOT_A_NUMBER = std::numeric_limits<double>::quiet_NaN();
	constexpr double INFINITE = std::numeric_limits<double>::infinity();

	bool Finite(Double3 value) {
		return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
	}

	// Runs every library entry point once on a shape: a march, a rider through
	// a live depth change, and (for spheres) a small table bake. Anything that
	// claims success must hand back finite numbers.
	void Exercise(const WormholeShape &shape, double lens) {
		CHECK(std::isfinite(BoundingRadius(shape)));
		CHECK(FeatureLength(shape) >= MINIMUM_LENGTH);
		CHECK(std::isfinite(LensBound(shape, lens)));
		const WormholeRay ray{MouthSide::A, {0.1, 0.05, -5.0}, {0.0, 0.0, 1.0}};
		const MarchExit exit = March(shape, lens, ray, RenderSettings(shape));
		if (!exit.Lost) CHECK((Finite(exit.Position) && Finite(exit.Direction)));
		std::optional<WormholeRider> rider =
			EnterRider(shape, MouthSide::A, {0.05, 0.0, -0.2}, {0.0, 0.0, 3.0});
		if (rider) {
			RiderAxes axes;
			TransportAxes(shape, rider->State, axes);
			const RiderStep step = AdvanceOrientedRider(shape, *rider, axes, 0.5, RiderSettings(shape));
			if (step.Left) CHECK((Finite(step.Position) && Finite(step.Velocity)));
			WormholeShape deeper = shape;
			deeper.Depth = shape.Depth * 3.0;
			(void)RescaleRider(*rider, shape, deeper);
		}
		if (shape.Kind == ShapeKind::Sphere) (void)BakeLensTable(shape, lens, 8, 8);
	}
}

TEST_CASE("Every combination of extreme parameters runs to an answer") {
	// Zero, negative, sub-floor, normal, huge, NaN and infinity on every length,
	// over every shape. Deterministic: a fixed LCG picks 600 combinations.
	const double values[] = {0.0, -1.0, 1e-9, 1e-3, 1.0, 1e6, NOT_A_NUMBER, INFINITE};
	uint64_t seed = 7;
	const auto pick = [&] {
		seed = seed * 6364136223846793005ull + 1442695040888963407ull;
		return values[(seed >> 33) % 8];
	};
	for (int index = 0; index < 600; ++index) {
		WormholeShape shape;
		shape.Kind = ShapeKind(index % 6);
		shape.Size = {pick(), pick(), pick()};
		shape.Depth = pick();
		shape.Squash = pick();
		shape.Softness = pick();
		Exercise(shape, pick());
	}
	// Found by the sweep: a 1 mm sphere whose softness reads as its depth made
	// the step's minimum exceed its maximum, and std::clamp aborted.
	const WormholeShape tiny{
		.Kind = ShapeKind::Sphere,
		.Size = {NOT_A_NUMBER, -1.0, -1.0},
		.Depth = 0.0,
		.Squash = -1.0,
		.Softness = INFINITE
	};
	Exercise(tiny, 0.0);
	CHECK(EffectiveSoftness(tiny) == EffectiveDepth(tiny));
}

TEST_CASE("Zero and non-finite authored numbers read as the floor, the cap or the neutral value") {
	// A zero depth is floored at 1 mm, and softness is capped at that depth.
	const WormholeShape flat{
		.Kind = ShapeKind::Sphere, .Size = {1.0, 1.0, 1.0}, .Depth = 0.0, .Softness = 0.5
	};
	CHECK(EffectiveDepth(flat) == MINIMUM_LENGTH);
	CHECK(EffectiveSoftness(flat) == MINIMUM_LENGTH);
	CHECK(FeatureLength(flat) == MINIMUM_LENGTH);

	const WormholeShape shape{
		.Kind = ShapeKind::Box,
		.Size = {NOT_A_NUMBER, INFINITE, -2.0},
		.Depth = NOT_A_NUMBER,
		.Squash = NOT_A_NUMBER,
		.Softness = NOT_A_NUMBER
	};
	CHECK(EffectiveDepth(shape) == MINIMUM_LENGTH);
	CHECK(EffectiveSquash(shape) == 1.0);
	CHECK(EffectiveSoftness(shape) == MINIMUM_SOFTNESS_RATIO * FeatureLength(shape));
	CHECK(BoundingRadius(shape) < 2.0 * MAXIMUM_LENGTH);
	CHECK(LensBound(shape, NOT_A_NUMBER) == AUTO_LENS_RATIO * BoundingRadius(shape));
	CHECK(LensBound(shape, INFINITE) == AUTO_LENS_RATIO * BoundingRadius(shape));
	CHECK(LensBound(shape, 0.0) == AUTO_LENS_RATIO * BoundingRadius(shape));
	CHECK(LensBound(shape, 1e-9) == MINIMUM_LENS_RATIO * BoundingRadius(shape));
	CHECK(LensBound(shape, 1e30) == MAXIMUM_LENS_RATIO * BoundingRadius(shape));
}

TEST_CASE("Depth reads up to ten studs whatever the mouth's size, and softness stays relative to it") {
	for (const double size : {0.5, 1.0, 100.0}) {
		WormholeShape shape{.Kind = ShapeKind::Sphere, .Size = {size, size, size}, .Depth = 10.0};
		CHECK(EffectiveDepth(shape) == 10.0);
		shape.Depth = 11.0;
		CHECK(EffectiveDepth(shape) == 10.0);
		shape.Softness = 1e9;
		CHECK(EffectiveSoftness(shape) == std::min(10.0, MAXIMUM_SOFTNESS_RATIO * size));
	}
}

TEST_CASE("A sphere table whose trace would hit the step cap is refused quickly") {
	// Found by the sweep: a 1 mm feature under a lens millions of features wide
	// spent up to 12 s per bake running into the cap.
	const WormholeShape shape{
		.Kind = ShapeKind::Sphere, .Size = {1e4, 1.0, 1.0}, .Depth = 1e-3, .Squash = 1.0, .Softness = 0.0
	};
	const auto started = std::chrono::steady_clock::now();
	CHECK_FALSE(BakeLensTable(shape, 1e30, 8, 8));
	CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(1));
}

TEST_CASE("At the ends of every valid range the render march loses no more than the reference") {
	// What the ranges in Shape.hpp and the render step cap are for: a throat long
	// against its mouth loses rays the reference keeps when the cap does not grow
	// with it, and a zero softness
	// creased the rim. At the clamped ends the two marches agree to 4 % (the
	// worst measured is 3.6 %, a box at the softness floor).
	const auto lostShare = [](const WormholeShape &shape, const MarchSettings &settings) {
		const double lens = LensBound(shape, 0.0);
		int lost = 0;
		for (int i = 0; i < 15; ++i)
			for (int j = 0; j < 15; ++j) {
				const Double3 origin{0.0, 0.0, -lens * 1.5};
				const Double3 target{(i - 7) / 7.0 * lens, (j - 7) / 7.0 * lens, 0.0};
				lost += March(shape, lens, {MouthSide::A, origin, (target - origin).Unit()}, settings).Lost;
			}
		return lost / 225.0;
	};
	for (int kind = 0; kind < 6; ++kind) {
		WormholeShape base{
			.Kind = ShapeKind(kind), .Size = {1.0, 1.0, 1.0}, .Depth = 0.5, .Squash = 1.0, .Softness = 0.1
		};
		if (kind == 1) base.Size = {1.0, 0.3, 0.05};
		if (kind == 4) base.Size = {1.0, 0.3, 0.3};
		for (const WormholeShape &shape :
			 {WormholeShape{base.Kind, base.Size, 1e9, 1.0, 0.1},
			  WormholeShape{base.Kind, base.Size, 3.0, 1.0, 0.1},
			  WormholeShape{base.Kind, base.Size, 0.5, 0.0, 0.1},
			  WormholeShape{base.Kind, base.Size, 0.5, 1e9, 0.1},
			  WormholeShape{base.Kind, base.Size, 0.5, 1.0, 0.0}}) {
			CAPTURE(kind, EffectiveDepth(shape), EffectiveSquash(shape), EffectiveSoftness(shape));
			CHECK(
				lostShare(shape, RenderSettings(shape)) <= lostShare(shape, ReferenceSettings(shape)) + 0.04
			);
		}
	}
}
