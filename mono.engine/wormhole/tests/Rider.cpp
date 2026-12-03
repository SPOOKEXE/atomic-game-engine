#include <engine/testing/Suite.hpp>
#include <engine/wormhole/Rider.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>

TEST_SUITE_ID("engine.wormhole.rider")
TEST_DEPENDS("engine.wormhole.march")

using namespace engine::wormhole;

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
	// A coin-shaped doorway with a 1 mm throat. 100 m/s over 1/20 s is 5 m, so the
	// whole crossing happens inside one call.
	const WormholeShape shape{
		.Kind = ShapeKind::Disc, .Size = {0.5, 0.0, 0.002}, .Depth = 0.001, .Softness = 0.001
	};
	const double lens = DefaultLensRadius(shape);
	const Double3 velocity{30.0, 0.0, -100.0};
	std::optional<WormholeRider> rider = EnterRider(shape, MouthSide::A, {-0.1, 0.05, 0.3}, velocity);
	REQUIRE(rider);
	CHECK(rider->Speed == velocity.Length());

	const RiderStep step = AdvanceRider(shape, lens, *rider, 1.0 / 20.0, RiderSettings(shape));
	CAPTURE(step.Substeps, step.RemainingSeconds, step.CrossingSeconds);
	REQUIRE_FALSE(step.Lost);
	REQUIRE(step.Left);
	CHECK(step.LeftSide == MouthSide::B);
	CHECK(step.CrossedCentre);
	// The coin face is flat, so the far side hands back the velocity mirrored in
	// it. What is left is step error at the rim blends, which meet in a crease at
	// w = 0 when Softness equals Depth: about 1e-5 at rider steps.
	const Double3 expected{30.0, 0.0, 100.0};
	CHECK((step.Velocity - expected).Length() < 1e-4 * expected.Length());
	CHECK(std::abs(step.Velocity.Length() - velocity.Length()) < 1e-9);
	// The face is 0.302 m away along z at 100 m/s.
	CHECK(std::abs(step.CrossingSeconds - 0.298 / 100.0) < 1e-4);
	CHECK(step.RemainingSeconds > 0.0);
}
