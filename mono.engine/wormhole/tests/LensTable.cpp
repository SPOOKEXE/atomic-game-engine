#include <engine/testing/Suite.hpp>
#include <engine/wormhole/LensTable.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <numbers>

TEST_SUITE_ID("engine.wormhole.lenstable")
TEST_DEPENDS("engine.wormhole.march")

using namespace engine::wormhole;

namespace {

	double AngleDegrees(Double3 a, Double3 b) {
		const Double3 u = a.Unit();
		const Double3 v = b.Unit();
		const Double3 cross{u.Y * v.Z - u.Z * v.Y, u.Z * v.X - u.X * v.Z, u.X * v.Y - u.Y * v.X};
		return std::atan2(cross.Length(), u.Dot(v)) * 180.0 / std::numbers::pi;
	}

	// A fixed sequence so the sampled rays are the same every run.
	struct Sequence {
		uint64_t State = 0x9E3779B97F4A7C15ull;
		double Next() {
			State = State * 6364136223846793005ull + 1442695040888963407ull;
			return static_cast<double>(State >> 11) * 0x1.0p-53;
		}
		Double3 InBall(double radius) {
			while (true) {
				const Double3 point{2.0 * Next() - 1.0, 2.0 * Next() - 1.0, 2.0 * Next() - 1.0};
				if (point.Dot(point) <= 1.0) {
					return point * radius;
				}
			}
		}
	};

}

TEST_CASE("The sphere lens table matches the general march") {
	const WormholeShape shape{
		.Kind = ShapeKind::Sphere, .Size = {1.0, 1.0, 1.0}, .Depth = 0.5, .Softness = 0.2
	};
	const double lens = DefaultLensRadius(shape);
	// 256 squared measures a 0.024 degree mean (0.009 at the plan's 512, 0.15 at
	// 128): resolution, not integration, is what the error is made of.
	const std::optional<LensTable> table = BakeLensTable(shape, lens, 256, 256);
	REQUIRE(table);
	CHECK_FALSE(BakeLensTable({.Kind = ShapeKind::Box}, lens, 8, 8));
	// A set cancel flag stops a bake instead of finishing it.
	const std::atomic<bool> cancelled = true;
	CHECK_FALSE(BakeLensTable(shape, lens, 8, 8, &cancelled));

	// Rays from both sides, aimed through a ball around the mouth so nearly all
	// of them bend; rays aimed away would flatter the mean.
	Sequence sequence;
	const MarchSettings reference = ReferenceSettings(shape);
	double errorSum = 0.0;
	double worst = 0.0;
	int compared = 0;
	int sideMismatches = 0;
	int lost = 0;
	constexpr int RAYS = 160;
	for (int ray = 0; ray < RAYS; ++ray) {
		const MouthSide side = ray % 2 == 0 ? MouthSide::A : MouthSide::B;
		Double3 origin = sequence.InBall(lens);
		while (origin.Length() < 1.5) {
			origin = sequence.InBall(lens);
		}
		const Double3 target = sequence.InBall(1.6);
		const WormholeRay wormholeRay{side, origin, target - origin};
		const MarchExit marched = March(shape, lens, wormholeRay, reference);
		const MarchExit looked = LookupLens(*table, wormholeRay);
		if (marched.Lost || looked.Lost) {
			++lost;
			continue;
		}
		if (marched.Side != looked.Side) {
			++sideMismatches;
			continue;
		}
		const double error = AngleDegrees(marched.Direction, looked.Direction);
		errorSum += error;
		worst = std::max(worst, error);
		++compared;
	}
	const double mean = errorSum / compared;
	CAPTURE(mean, worst, compared, sideMismatches, lost);
	CHECK(mean < 0.1);
	CHECK(sideMismatches <= RAYS / 50);
	CHECK(compared >= RAYS * 9 / 10);
}
