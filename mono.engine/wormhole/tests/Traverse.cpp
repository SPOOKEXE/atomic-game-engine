#include <engine/testing/Suite.hpp>
#include <engine/wormhole/Traverse.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <numbers>

TEST_SUITE_ID("engine.wormhole.traverse")
TEST_DEPENDS("engine.wormhole.rider")

using namespace engine::wormhole;

namespace {
	bool InsidePiece(const FramePiece &piece, Double3 point) {
		const Double3 offset = point - piece.Centre;
		const double c = std::cos(piece.TurnZ);
		const double s = std::sin(piece.TurnZ);
		const double x = c * offset.X + s * offset.Y;
		const double y = -s * offset.X + c * offset.Y;
		return std::abs(x) <= piece.HalfExtent.X + 1e-9 && std::abs(y) <= piece.HalfExtent.Y + 1e-9 &&
			   std::abs(offset.Z) <= piece.HalfExtent.Z + 1e-9;
	}
}

TEST_CASE(
	"A doorway captures only through its opening, and its frame covers every bent point past its clearance"
) {
	const std::array<WormholeShape, 3> doors{
		WormholeShape{.Kind = ShapeKind::Disc, .Size = {0.6, 0.6, 0.03}, .Depth = 0.15, .Softness = 0.05},
		WormholeShape{.Kind = ShapeKind::Box, .Size = {0.6, 0.4, 0.03}, .Depth = 0.15, .Softness = 0.05},
		WormholeShape{.Kind = ShapeKind::Prism, .Size = {0.8, 0.8, 0.03}, .Depth = 0.15, .Softness = 0.05},
	};
	for (const WormholeShape &door : doors) {
		CAPTURE(static_cast<int>(door.Kind));
		REQUIRE(IsThinShape(door));
		std::array<FramePiece, MAX_FRAME_PIECES> pieces;
		const size_t count = FramePieces(door, pieces);
		REQUIRE(count > 0);
		// Straight at the middle of the opening is captured where the slab begins.
		const std::optional<double> through = FirstCapture(door, {0.0, 0.0, -1.0}, {0.0, 0.0, 1.0});
		REQUIRE(through);
		CHECK(std::abs(-1.0 + 2.0 * *through + (0.03 + EffectiveSoftness(door))) < 1e-3);
		// Every point near the outline, past the frame's clearance, that is not
		// flat on the sheet and not in the capture region lies inside a frame box.
		const double clearance = FrameClearance(door);
		CHECK(clearance > 0.0);
		for (int index = 0; index < 720; ++index) {
			const double angle = index * 2.0 * std::numbers::pi / 720.0;
			for (double out = 0.0; out < 0.2; out += 0.01) {
				Double3 point{std::cos(angle), std::sin(angle), 0.0};
				// March outward from the centre to the outline, then past it.
				double reach = 0.0;
				while (OpeningDistance(door, point.X * reach, point.Y * reach) < 0.0)
					reach += 1e-3;
				point = point * (reach + out);
				if (out < clearance + 2e-3) continue;
				const bool bent = ShapeDistance(door, point) <= EffectiveSoftness(door);
				if (!bent || CaptureDistance(door, point) <= 0.0) continue;
				bool covered = false;
				for (size_t piece = 0; piece < count; ++piece)
					covered = covered || InsidePiece(pieces[piece], point);
				CHECK(covered);
			}
		}
	}
	const WormholeShape thick{.Kind = ShapeKind::Cylinder, .Size = {0.5, 0.5, 0.4}};
	std::array<FramePiece, MAX_FRAME_PIECES> none;
	CHECK_FALSE(IsThinShape(thick));
	CHECK(FramePieces(thick, none) == 0);
}

TEST_CASE("Carried axes stay orthonormal and come out reflected on the far sheet") {
	const WormholeShape shape{
		.Kind = ShapeKind::Sphere, .Size = {0.6, 0.6, 0.6}, .Depth = 0.15, .Softness = 0.05
	};
	std::optional<WormholeRider> rider = EnterRider(shape, MouthSide::A, {0.0, 0.0, -0.7}, {0.0, 0.0, 2.0});
	REQUIRE(rider);
	RiderAxes axes;
	TransportAxes(shape, rider->State, axes);
	const RiderStep step = AdvanceOrientedRider(shape, *rider, axes, 2.0, RiderSettings(shape));
	REQUIRE(step.Left);
	CHECK(step.LeftSide == MouthSide::B);
	const std::array<Double3, 3> columns = AxesRotation(axes);
	for (size_t a = 0; a < 3; ++a)
		for (size_t b = 0; b < 3; ++b)
			CHECK(std::abs(columns[a].Dot(columns[b]) - (a == b ? 1.0 : 0.0)) < 1e-6);
	const Double3 &x = columns[0];
	const Double3 &y = columns[1];
	const Double3 cross{x.Y * y.Z - x.Z * y.Y, x.Z * y.X - x.X * y.Z, x.X * y.Y - x.Y * y.X};
	// The surface's parity: a trip to the other sheet is a reflection there,
	// which side B's chart reflection undoes.
	CHECK(cross.Dot(columns[2]) < -0.999);
}

TEST_CASE("A rider looks smaller the deeper it is in the throat, and real size on a flat sheet") {
	const WormholeShape shape{
		.Kind = ShapeKind::Sphere, .Size = {1.0, 1.0, 1.0}, .Depth = 0.25, .Softness = 0.1
	};
	const double depth = EffectiveDepth(shape);
	CHECK(ApparentScale(shape, {2.0, 0.0, 0.0, -depth}) == 1.0);
	CHECK(ApparentScale(shape, {2.0, 0.0, 0.0, depth * 1.5}) == 1.0);
	CHECK(ApparentScale(shape, {1.0, 0.0, 0.0, 0.0}) == MINIMUM_APPARENT_SCALE);
	double previous = 2.0;
	for (int step = 0; step <= 20; ++step) {
		const double scale = ApparentScale(shape, {1.0, 0.0, 0.0, -depth * (1.0 - step / 20.0)});
		CHECK(scale < previous);
		previous = scale;
	}
	// Symmetric: the same depth on side B looks the same size.
	CHECK(ApparentScale(shape, {1.0, 0.0, 0.0, 0.1}) == ApparentScale(shape, {1.0, 0.0, 0.0, -0.1}));
	CHECK(ApparentScale(shape, {1.0, 0.0, 0.0, std::nan("")}) == MINIMUM_APPARENT_SCALE);
}
