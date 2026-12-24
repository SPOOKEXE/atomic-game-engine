#include <engine/testing/Suite.hpp>
#include <engine/wormhole/Traverse.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>
#include <optional>

TEST_SUITE_ID("engine.wormhole.rider")
TEST_DEPENDS("engine.wormhole.march")

using namespace engine::wormhole;

namespace {
	// The axes a rider at `state` starts out carrying.
	RiderAxes AxesAt(const WormholeShape &shape, const SurfaceState &state) {
		RiderAxes axes;
		TransportAxes(shape, state, axes);
		return axes;
	}
}

TEST_CASE("A live depth or squash change keeps the rider's fraction of the way through") {
	const WormholeShape from{
		.Kind = ShapeKind::Sphere, .Size = {1.0, 1.0, 1.0}, .Depth = 1.0, .Softness = 0.1
	};
	const std::optional<SurfaceState> state = Settle(from, {1.0, 0.0, 0.0, -0.3}, {0.0, 0.6, 0.0, 0.8});
	REQUIRE(state);
	WormholeRider rider{*state, 2.0};
	const double fraction = rider.State.Position.W / EffectiveDepth(from);

	WormholeShape deeper = from;
	deeper.Depth = 2.5;
	REQUIRE(RescaleRider(rider, from, deeper));
	CHECK(std::abs(rider.State.Position.W / EffectiveDepth(deeper) - fraction) < 1e-14);
	CHECK(std::abs(SurfaceDistance(deeper, rider.State.Position)) < 1e-10);

	WormholeShape pinched = deeper;
	pinched.Squash = 0.6;
	pinched.Depth = 0.01;
	REQUIRE(RescaleRider(rider, deeper, pinched));
	CHECK(std::abs(rider.State.Position.W / EffectiveDepth(pinched) - fraction) < 1e-14);
	CHECK(std::abs(SurfaceDistance(pinched, rider.State.Position)) < 1e-10);
	CHECK(std::abs(rider.State.Direction.Length() - 1.0) < 1e-14);
	CHECK(rider.Speed == 2.0);
}

TEST_CASE("A fast rider through a 1 mm throat arrives on side B with its velocity mapped") {
	// A coin-shaped doorway with a 1 mm throat, ridden one frame at a time at
	// 30, 60, 144 and 240 FPS. 100 m/s is 0.42 m or more a frame, so the face
	// is captured, crossed and left inside one frame.
	const int rate = GENERATE(30, 60, 144, 240);
	CAPTURE(rate);
	const WormholeShape shape{
		.Kind = ShapeKind::Disc, .Size = {0.5, 0.0, 0.002}, .Depth = 0.001, .Softness = 0.001
	};
	const double seconds = 1.0 / rate;
	const Double3 start{-0.1, 0.05, 0.3};
	const Double3 velocity{30.0, 0.0, -100.0};
	const std::optional<double> captured = FirstCapture(shape, start, start + velocity * seconds);
	REQUIRE(captured);
	const double outside = *captured * seconds;
	std::optional<WormholeRider> rider =
		EnterRider(shape, MouthSide::A, start + velocity * outside, velocity);
	REQUIRE(rider);
	CHECK(rider->Speed == velocity.Length());

	RiderAxes axes = AxesAt(shape, rider->State);
	const RiderStep step = AdvanceOrientedRider(shape, *rider, axes, seconds - outside, RiderSettings(shape));
	CAPTURE(step.Substeps, step.RemainingSeconds, step.CrossingSeconds);
	REQUIRE_FALSE(step.Lost);
	CHECK(step.CrossedCentre);
	// The face is 0.298 m away along z at 100 m/s.
	CHECK(std::abs(outside + step.CrossingSeconds - 0.298 / 100.0) < 1e-4);
	REQUIRE(step.Left);
	CHECK(step.LeftSide == MouthSide::B);
	// The coin face is flat, so the far side hands back the velocity mirrored in
	// it. What is left is step error at the rim blends, which meet in a crease at
	// w = 0 when Softness equals Depth: about 1e-5 at rider steps.
	const Double3 expected{30.0, 0.0, 100.0};
	CHECK((step.Velocity - expected).Length() < 1e-4 * expected.Length());
	CHECK(std::abs(step.Velocity.Length() - velocity.Length()) < 1e-9);
	CHECK(step.RemainingSeconds > 0.0);
}

TEST_CASE("A rider that walks along a 1 mm doorway goes as far as it walks") {
	const WormholeShape shape{
		.Kind = ShapeKind::Box, .Size = {2.5, 3.5, 0.05}, .Depth = 0.001, .Softness = 0.001
	};
	// Before the middle, on the far wall and at the rim blend.
	const double w = GENERATE(-0.0004, 0.0003, 0.00099);
	CAPTURE(w);
	const std::optional<SurfaceState> state = Settle(shape, {1.0, -0.8, 0.0508, w}, {-1.0, 0.1, 0.0, 0.0});
	REQUIRE(state);
	const auto apart = [&](const WormholeRider &rider) {
		const Double4 from = state->Position, to = rider.State.Position;
		return std::hypot(to.X - from.X, to.Y - from.Y);
	};
	WormholeRider rider{*state, 16.0};
	RiderAxes axes = AxesAt(shape, *state);
	const RiderStep step = AdvanceOrientedRider(shape, rider, axes, 1.0 / 30.0, RiderSettings(shape));
	CAPTURE(step.Substeps);
	CHECK_FALSE(step.Lost);
	CHECK_FALSE(step.Left);
	CHECK(std::abs(apart(rider) - 16.0 / 30.0) < 1e-6);
	CHECK(std::abs(rider.State.Position.W - state->Position.W) < 1e-6);
	CHECK(std::abs(SurfaceDistance(shape, rider.State.Position)) < 1e-9);
	CHECK(step.Substeps < 32);

	// With too few substeps to get there it gets less far and goes on from there.
	MarchSettings few = FixedStepSettings(0.01, 5);
	WormholeRider slow{*state, 16.0};
	RiderAxes slowAxes = AxesAt(shape, *state);
	for (int call = 1; call <= 3; ++call) {
		CHECK_FALSE(AdvanceOrientedRider(shape, slow, slowAxes, 1.0 / 30.0, few).Lost);
		CHECK(std::abs(apart(slow) - 0.05 * call) < 1e-6);
	}
}

TEST_CASE("a rider that starts anywhere inside a mouth gets out of it", "[wormhole][rider]") {
	const auto shape = GENERATE(
		WormholeShape{.Kind = ShapeKind::Box, .Size = {2.5, 3.5, 0.05}, .Depth = 0.001, .Softness = 0.001},
		WormholeShape{.Kind = ShapeKind::Box, .Size = {2.0, 2.0, 2.0}, .Depth = 0.5, .Softness = 0.1},
		WormholeShape{.Kind = ShapeKind::Sphere, .Size = {2.0, 2.0, 2.0}, .Depth = 0.5, .Softness = 0.1},
		WormholeShape{.Kind = ShapeKind::Disc, .Size = {2.0, 2.0, 0.05}, .Depth = 0.001, .Softness = 0.001},
		WormholeShape{.Kind = ShapeKind::Prism, .Size = {2.0, 2.0, 0.05}, .Depth = 0.001, .Softness = 0.001},
		WormholeShape{.Kind = ShapeKind::Torus, .Size = {2.0, 0.6, 0.6}, .Depth = 0.2, .Softness = 0.05},
		WormholeShape{.Kind = ShapeKind::Cylinder, .Size = {1.0, 1.0, 1.0}, .Depth = 0.2, .Softness = 0.05}
	);
	CAPTURE(int(shape.Kind), shape.Size.Z);
	const MarchSettings settings = RiderSettings(shape);
	int inside = 0, out = 0;
	for (int x = -4; x <= 4; ++x)
		for (int y = -4; y <= 4; ++y)
			for (int z = -4; z <= 4; ++z)
				for (int turn = 0; turn < 8; ++turn) {
					const Double3 at{shape.Size.X * x / 3.7, shape.Size.X * y / 3.7, shape.Size.Z * z / 3.7};
					if (CaptureDistance(shape, at) >= 0.0) continue;
					++inside;
					const double angle = turn * 0.785 + 0.1;
					const Double3 way = Double3{std::cos(angle), 0.3, std::sin(angle)}.Unit();
					std::optional<WormholeRider> rider = EnterRider(shape, MouthSide::A, at, way * 16.0);
					REQUIRE(rider);
					RiderAxes axes = AxesAt(shape, rider->State);
					bool left = false;
					for (int tick = 0; tick < 60 && !left; ++tick) {
						const RiderStep step =
							AdvanceOrientedRider(shape, *rider, axes, 1.0 / 30.0, settings);
						CAPTURE(at.X, at.Y, at.Z, turn, tick);
						REQUIRE_FALSE(step.Lost);
						left = step.Left;
					}
					out += left ? 1 : 0;
				}
	REQUIRE(inside > 100);
	// A few wind round a long throat for longer than this watches.
	CHECK(out >= inside * 9 / 10);

	// Behind a doorway's middle and walking back, it goes back out on its own side.
	if (IsThinShape(shape)) {
		const double half = 0.5 * shape.Size.Z;
		for (const double side : {-1.0, 1.0}) {
			std::optional<WormholeRider> rider =
				EnterRider(shape, MouthSide::A, {0.1, 0.1, side * half}, {0.0, 0.0, side * 16.0});
			REQUIRE(rider);
			RiderAxes axes = AxesAt(shape, rider->State);
			const RiderStep step = AdvanceOrientedRider(shape, *rider, axes, 1.0 / 30.0, settings);
			CHECK(step.Left);
			CHECK(step.LeftSide == MouthSide::A);
			CHECK(step.Position.Z * side > half);
		}
	}
}
