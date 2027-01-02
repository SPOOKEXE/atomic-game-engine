#include <engine/collision/TriangleMesh.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/testing/Suite.hpp>

// Private: GJK and EPA are the narrow phase's own machinery and nothing outside
// this module has a use for either.
#include "ContactPairs.hpp"
#include "ConvexQuery.hpp"
#include "RoundPath.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

TEST_SUITE_ID("engine.physics.convexquery")
// The exact pairs are the oracle every case here is checked against.
TEST_DEPENDS("engine.physics.narrowphase")
TEST_DEPENDS("engine.core.types.cframe")

using Catch::Approx;
using engine::core::CFrame;
using engine::core::Vector3;
using engine::physics::ClosestPoints;
using engine::physics::ContactBetween;
using engine::physics::ContactSolution;
using engine::physics::ConvexPenetration;
using engine::physics::ConvexSeparation;
using engine::physics::ConvexSweep;
using engine::physics::PenetrationBetween;
using engine::physics::ShapeInstance;
using engine::physics::SweepConvex;
using engine::physics::SweepConvexMotion;
using engine::scene::ShapeKind;

namespace {
	ShapeInstance Box(const Vector3 &at, const Vector3 &half, const CFrame &turn = CFrame{}) {
		return ShapeInstance{CFrame{at} * turn, half, ShapeKind::Box};
	}

	ShapeInstance Sphere(const Vector3 &at, float radius) {
		return ShapeInstance{CFrame{at}, Vector3{radius, radius, radius}, ShapeKind::Sphere};
	}
}

TEST_CASE("two separated boxes report the gap between their faces", "[convexquery]") {
	// The arithmetic is checkable by hand, which is what a first case should be:
	// unit cubes four metres apart centre to centre are three metres apart face
	// to face.
	const ShapeInstance left = Box(Vector3{0.0f, 0.0f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});
	const ShapeInstance right = Box(Vector3{4.0f, 0.0f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});

	const ConvexSeparation gap = ClosestPoints(left, right);
	CHECK_FALSE(gap.Overlapping);
	CHECK(gap.Distance == Approx(3.0f).margin(1e-3f));
	CHECK(gap.OnFirst.X == Approx(0.5f).margin(1e-3f));
	CHECK(gap.OnSecond.X == Approx(3.5f).margin(1e-3f));
}

TEST_CASE("two separated spheres report the gap between their surfaces", "[convexquery]") {
	// The case that fails if the search direction reaches `SupportPoint`
	// unnormalised: a sphere's support is `centre + direction * radius`, so a
	// direction of length three is a sphere three times too big and the gap
	// comes out negative.
	const ShapeInstance left = Sphere(Vector3{0.0f, 0.0f, 0.0f}, 1.0f);
	const ShapeInstance right = Sphere(Vector3{10.0f, 0.0f, 0.0f}, 2.0f);

	const ConvexSeparation gap = ClosestPoints(left, right);
	CHECK_FALSE(gap.Overlapping);
	CHECK(gap.Distance == Approx(7.0f).margin(1e-3f));
	CHECK(gap.OnFirst.X == Approx(1.0f).margin(1e-3f));
	CHECK(gap.OnSecond.X == Approx(8.0f).margin(1e-3f));
}

TEST_CASE("a diagonal gap is the distance between two corners", "[convexquery]") {
	// A closest feature that is a vertex on both shapes, which is the simplex
	// case a search that only ever reduces to a face gets wrong.
	const ShapeInstance left = Box(Vector3{0.0f, 0.0f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});
	const ShapeInstance right = Box(Vector3{3.0f, 3.0f, 3.0f}, Vector3{0.5f, 0.5f, 0.5f});

	const ConvexSeparation gap = ClosestPoints(left, right);
	CHECK_FALSE(gap.Overlapping);

	const Vector3 corner{0.5f, 0.5f, 0.5f};
	const Vector3 other{2.5f, 2.5f, 2.5f};
	CHECK(gap.Distance == Approx((other - corner).Magnitude()).margin(1e-3f));
}

TEST_CASE("overlapping shapes say so rather than reporting a distance", "[convexquery]") {
	// GJK answers "are they apart, and by how much". A caller wanting a depth
	// asks the other function, and the split is what keeps the cheap query cheap.
	const ShapeInstance left = Box(Vector3{0.0f, 0.0f, 0.0f}, Vector3{1.0f, 1.0f, 1.0f});
	const ShapeInstance right = Box(Vector3{1.0f, 0.0f, 0.0f}, Vector3{1.0f, 1.0f, 1.0f});

	CHECK(ClosestPoints(left, right).Overlapping);
	CHECK(ClosestPoints(left, left).Overlapping);
}

TEST_CASE("the penetration of two boxes is the overlap along the shallowest axis", "[convexquery]") {
	// **The normal points from the first shape toward the second**, which is the
	// convention every pair function in this module obeys and the one thing a
	// general algorithm can get backwards without anything failing to build -
	// the symptom is two shapes that suck together instead of pushing apart.
	const ShapeInstance left = Box(Vector3{0.0f, 0.0f, 0.0f}, Vector3{1.0f, 1.0f, 1.0f});
	const ShapeInstance right = Box(Vector3{1.5f, 0.0f, 0.0f}, Vector3{1.0f, 1.0f, 1.0f});

	const ConvexPenetration hit = PenetrationBetween(left, right);
	REQUIRE(hit.Overlapping);
	CHECK(hit.Depth == Approx(0.5f).margin(1e-2f));
	CHECK(hit.Normal.X == Approx(1.0f).margin(1e-2f));
}

TEST_CASE("the penetration of two spheres is what the analytic pair says", "[convexquery]") {
	// Sphere against sphere is exact and closed form, so any disagreement here
	// is the general algorithm being wrong rather than the oracle being
	// approximate.
	const ShapeInstance left = Sphere(Vector3{0.0f, 0.0f, 0.0f}, 1.0f);
	const ShapeInstance right = Sphere(Vector3{1.5f, 0.0f, 0.0f}, 1.0f);

	const ContactSolution exact = ContactBetween(left, right);
	REQUIRE(exact.Touching);

	const ConvexPenetration hit = PenetrationBetween(left, right);
	REQUIRE(hit.Overlapping);
	CHECK(hit.Depth == Approx(exact.Penetrations[0]).margin(1e-2f));
	CHECK(hit.Normal.Dot(exact.Normal) > 0.99f);
}

TEST_CASE("the general answer agrees with the exact one over many placements", "[convexquery]") {
	// **The oracle case, and the reason box-box was worth keeping exact.** A
	// separating-axis search over two boxes is closed form; a Minkowski-difference
	// search is not, and running them against each other over a sweep of
	// placements is what says the general one is right rather than plausible.
	const ShapeInstance anchor = Box(Vector3{0.0f, 0.0f, 0.0f}, Vector3{1.0f, 0.75f, 0.5f});

	size_t compared = 0;
	for (int step = 1; step < 18; step++) {
		const auto offset = static_cast<float>(step) * 0.1f;
		const ShapeInstance moving = Box(Vector3{offset, 0.0f, 0.0f}, Vector3{1.0f, 0.75f, 0.5f});

		const ContactSolution exact = ContactBetween(anchor, moving);
		const ConvexPenetration hit = PenetrationBetween(anchor, moving);
		REQUIRE(exact.Touching == hit.Overlapping);
		if (!hit.Overlapping) {
			continue;
		}

		compared++;
		INFO("offset " << offset);

		// **The depth is the assertion; the axis is only one when it is
		// unique.** These are two boxes of the same size, so the overlaps on the
		// three axes are `2 - offset`, 1.5 and 1.0 - and wherever two of those
		// are equal there are two different minimum translations and a search is
		// free to return either. At an offset of one metre the x and z overlaps
		// are both exactly a metre, and the two implementations returned
		// perpendicular normals of the same length. Both are right.
		//
		// The sign is never asserted, for the same reason one step further: a
		// pair overlapping completely on an axis separates by pushing either way
		// along it.
		float overlaps[3] = {2.0f - offset, 1.5f, 1.0f};
		std::sort(std::begin(overlaps), std::end(overlaps));
		const bool unique = overlaps[1] - overlaps[0] > 1e-3f;
		if (unique) {
			CHECK(std::abs(hit.Normal.Dot(exact.Normal)) > 0.99f);
		}

		// The deepest point of the exact manifold is the same overlap the
		// general search reports, because both are the minimum translation -
		// and that holds whether or not the axis was unique.
		float deepest = 0.0f;
		for (size_t point = 0; point < exact.PointCount; point++) {
			deepest = std::max(deepest, exact.Penetrations[point]);
		}
		CHECK(hit.Depth == Approx(deepest).margin(1e-2f));
	}
	CHECK(compared > 5);
}

TEST_CASE("a ball that bites into a box is found at any corner, edge or face", "[convexquery]") {
	// The box and ball pair is closed form, so it is the oracle.
	uint32_t state = 77;
	const auto next = [&state](float low, float high) {
		state = state * 1664525u + 1013904223u;
		return low + (high - low) * static_cast<float>(state >> 8) / 16777216.0f;
	};
	size_t touching = 0, missed = 0, invented = 0, wrongDepth = 0, wrongWay = 0;
	for (int at = 0; at < 20000; at++) {
		const ShapeInstance box =
			Box(Vector3{next(-9.0f, 9.0f), next(-9.0f, 9.0f), next(-9.0f, 9.0f)},
				Vector3{next(0.1f, 1.0f), next(0.1f, 1.0f), next(0.1f, 1.0f)},
				CFrame::Angles(next(-3.0f, 3.0f), next(-3.0f, 3.0f), next(-3.0f, 3.0f)));
		const float radius = next(0.02f, 1.5f);
		// Where the surfaces are a given depth into each other, from a point of the
		// box's surface outwards.
		const Vector3 side{next(-1.0f, 1.0f), next(-1.0f, 1.0f), next(-1.0f, 1.0f)};
		const Vector3 rim{
			std::clamp(side.X * 2.0f, -1.0f, 1.0f) * box.Extent.X,
			std::clamp(side.Y * 2.0f, -1.0f, 1.0f) * box.Extent.Y,
			std::clamp(side.Z * 2.0f, -1.0f, 1.0f) * box.Extent.Z,
		};
		const float bite = next(-0.02f, 0.05f);
		const ShapeInstance ball =
			Sphere(box.Frame.PointToWorldSpace(rim + side.Unit() * (radius - bite)), radius);

		const ContactSolution exact = ContactBetween(box, ball);
		const ConvexPenetration hit = PenetrationBetween(box, ball);
		const float depth = exact.Touching ? exact.Penetrations[0] : 0.0f;
		touching += exact.Touching;
		missed += exact.Touching && depth > 1e-4f && !hit.Overlapping;
		invented += !exact.Touching && hit.Overlapping && hit.Depth > 1e-4f;
		if (!exact.Touching || !hit.Overlapping) continue;
		wrongDepth += std::abs(hit.Depth - depth) > 1e-3f;
		// A centre at the surface or inside may leave by one side as well as another.
		wrongWay += depth > 1e-3f && depth < radius - 1e-3f && hit.Normal.Dot(exact.Normal) < 0.99f;
	}
	CHECK(touching > 5000);
	CHECK(missed == 0);
	CHECK(invented == 0);
	CHECK(wrongDepth == 0);
	CHECK(wrongWay == 0);
}

TEST_CASE("two boxes that overlap are found however they are turned", "[convexquery]") {
	// Against the exact axes, over enough placements to meet the rare ones a
	// search circles in.
	uint32_t state = 77;
	const auto next = [&state](float low, float high) {
		state = state * 1664525u + 1013904223u;
		return low + (high - low) * static_cast<float>(state >> 8) / 16777216.0f;
	};
	const auto placed = [&](float reach) {
		const Vector3 at{next(-reach, reach), next(-reach, reach), next(-reach, reach)};
		const Vector3 half{next(0.1f, 1.0f), next(0.1f, 1.0f), next(0.1f, 1.0f)};
		return Box(at, half, CFrame::Angles(next(-3.0f, 3.0f), next(-3.0f, 3.0f), next(-3.0f, 3.0f)));
	};
	size_t touching = 0, missed = 0, invented = 0, wrongDepth = 0;
	for (int at = 0; at < 60000; at++) {
		const ShapeInstance one = placed(0.0f), two = placed(1.5f);
		const engine::physics::AxisChoice exact = engine::physics::BoxBoxAxis(one, two);
		const ConvexPenetration hit = PenetrationBetween(one, two);
		touching += exact.Touching;
		missed += exact.Touching && exact.Depth > 1e-4f && !hit.Overlapping;
		invented += !exact.Touching && hit.Overlapping && hit.Depth > 1e-4f;
		// The exact pair keeps a face that is a little deeper than the best edge.
		if (exact.Touching && hit.Overlapping)
			wrongDepth += hit.Depth > exact.Depth + 1e-3f || hit.Depth < exact.Depth * 0.97f - 4e-3f;
	}
	CHECK(touching > 20000);
	CHECK(missed == 0);
	CHECK(invented == 0);
	CHECK(wrongDepth == 0);
}

TEST_CASE("a turned box is handled as well as an axis-aligned one", "[convexquery]") {
	// A rotation is where a general search earns its keep, and it is also where
	// a support function that forgot to rotate the direction stops being wrong
	// in a way an axis-aligned case would show.
	const ShapeInstance anchor = Box(Vector3{0.0f, 0.0f, 0.0f}, Vector3{1.0f, 1.0f, 1.0f});
	const CFrame turned = CFrame::Angles(0.0f, 0.7854f, 0.0f);
	const ShapeInstance tilted = Box(Vector3{2.2f, 0.0f, 0.0f}, Vector3{1.0f, 1.0f, 1.0f}, turned);

	const ContactSolution exact = ContactBetween(anchor, tilted);
	const ConvexPenetration hit = PenetrationBetween(anchor, tilted);
	REQUIRE(exact.Touching == hit.Overlapping);

	if (hit.Overlapping) {
		CHECK(hit.Normal.Dot(exact.Normal) > 0.98f);
	}

	// And well apart, the gap is the distance between the two nearest faces.
	const ShapeInstance far = Box(Vector3{6.0f, 0.0f, 0.0f}, Vector3{1.0f, 1.0f, 1.0f}, turned);
	const ConvexSeparation gap = ClosestPoints(anchor, far);
	CHECK_FALSE(gap.Overlapping);
	CHECK(gap.Distance > 3.0f);
	CHECK(gap.Distance < 5.0f);
}

TEST_CASE("two shapes that only touch overlap at no depth", "[convexquery]") {
	// The honest answer, and it is what keeps a body resting exactly on a
	// surface from flickering between "apart" and "in".
	const ShapeInstance left = Box(Vector3{0.0f, 0.0f, 0.0f}, Vector3{1.0f, 1.0f, 1.0f});
	const ShapeInstance right = Box(Vector3{2.0f, 0.0f, 0.0f}, Vector3{1.0f, 1.0f, 1.0f});

	const ConvexPenetration hit = PenetrationBetween(left, right);
	if (hit.Overlapping) {
		CHECK(hit.Depth == Approx(0.0f).margin(1e-2f));
	} else {
		CHECK(ClosestPoints(left, right).Distance == Approx(0.0f).margin(1e-2f));
	}
}

TEST_CASE("two shapes far apart never say they overlap", "[convexquery]") {
	// The direction the failure has to run in. A missed contact for one tick is
	// a body sinking a millimetre; an invented one at a hundred metres is a
	// body thrown across the map.
	const ShapeInstance left = Box(Vector3{0.0f, 0.0f, 0.0f}, Vector3{1.0f, 1.0f, 1.0f});

	for (int step = 1; step < 40; step++) {
		const auto offset = static_cast<float>(step) * 3.7f;
		const ShapeInstance right = Sphere(Vector3{offset, offset * 0.3f, -offset * 0.7f}, 0.9f);
		CHECK_FALSE(PenetrationBetween(left, right).Overlapping);
		CHECK_FALSE(ClosestPoints(left, right).Overlapping);
	}
}

TEST_CASE("a shape against itself is the deepest overlap there is", "[convexquery]") {
	// Two coincident shapes make the Minkowski difference centred on the origin,
	// which is the case every stage of both searches divides by something in.
	const ShapeInstance box = Box(Vector3{3.0f, -2.0f, 1.0f}, Vector3{1.0f, 1.0f, 1.0f});

	const ConvexPenetration hit = PenetrationBetween(box, box);
	REQUIRE(hit.Overlapping);
	CHECK(hit.Depth == Approx(2.0f).margin(1e-2f));
	CHECK(hit.Normal.Magnitude() == Approx(1.0f).margin(1e-3f));
}

TEST_CASE("a sweep stops at the surface rather than in it", "[convexquery]") {
	// **The case continuous collision exists for.** A metre cube travelling
	// twenty metres in one step, at a thin wall four metres along: stepping the
	// transform puts it out the far side, and the narrow phase next tick finds
	// nothing because there is nothing left to find.
	const ShapeInstance bullet = Box(Vector3{0.0f, 0.0f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});
	const ShapeInstance wall = Box(Vector3{4.0f, 0.0f, 0.0f}, Vector3{0.05f, 5.0f, 5.0f});

	const ConvexSweep hit = SweepConvex(bullet, Vector3{20.0f, 0.0f, 0.0f}, wall);
	REQUIRE(hit.Hit);

	// It touches when its leading face reaches the wall's near face: the cube's
	// centre is at 4 - 0.05 - 0.5 = 3.45, which is 3.45 of the 20 metres.
	CHECK(hit.Fraction == Approx(3.45f / 20.0f).margin(2e-3f));

	// And the normal pushes it back the way it came.
	CHECK(hit.Normal.X == Approx(-1.0f).margin(1e-2f));
}

TEST_CASE("translation sweeps hit a wide thin floor at its surface", "[convexquery]") {
	for (const float half : {4096.0f, 1'000'000.0f}) {
		for (const float offset : {0.0f, 600'000.0f}) {
			CAPTURE(half, offset);
			const auto floor = Box(Vector3{offset, -1.0f, 0.0f}, Vector3{half, 1.0f, half});
			const auto body = Box(Vector3{offset, 3.0f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});
			const auto translated = SweepConvex(body, Vector3{0.0f, -5.0f, 0.0f}, floor);
			const auto moving = SweepConvexMotion(
				body,
				Vector3{0.0f, -300.0f, 0.0f},
				Vector3::Zero,
				floor,
				Vector3::Zero,
				Vector3::Zero,
				1.0f / 60.0f
			);
			const auto relative = SweepConvexMotion(
				body,
				Vector3{0.0f, -290.0f, 0.0f},
				Vector3::Zero,
				floor,
				Vector3{0.0f, 10.0f, 0.0f},
				Vector3::Zero,
				1.0f / 60.0f
			);
			for (const auto &hit : {translated, moving, relative}) {
				REQUIRE(hit.Hit);
				CHECK_FALSE(hit.ConservativeFallback);
				CHECK(hit.Fraction == Approx((2.5f - engine::physics::SWEEP_SKIN) / 5.0f).margin(1e-6f));
				CHECK(hit.Normal.Y == Approx(1.0f).margin(1e-6f));
				CHECK(std::abs(hit.Position.X - offset) <= 0.51f);
				CHECK(std::abs(hit.Position.Z) <= 0.51f);
			}
			CHECK(moving.ClosingSpeed == Approx(300.0f).margin(1e-4f));
			CHECK(relative.ClosingSpeed == Approx(300.0f).margin(1e-4f));
			CHECK(moving.Position.Y == Approx(0.0f).margin(1e-4f));
			CHECK(relative.Position.Y == Approx(10.0f * 2.5f / 300.0f).margin(1e-4f));
		}
	}
}

TEST_CASE("translation sweep keeps fixed orientation and rejects a near edge miss", "[convexquery]") {
	const auto turn = CFrame::Angles(0.0f, 0.0f, 0.4f);
	const Vector3 normal = turn.VectorToWorldSpace(Vector3::YAxis);
	const auto floor = Box(Vector3::Zero, Vector3{50.0f, 1.0f, 50.0f}, turn);
	const auto body = Box(normal * 4.0f, Vector3{0.5f, 0.5f, 0.5f}, turn);
	const auto hit = SweepConvexMotion(
		body, normal * -300.0f, Vector3::Zero, floor, Vector3::Zero, Vector3::Zero, 1.0f / 60.0f
	);
	REQUIRE(hit.Hit);
	CHECK(hit.Fraction == Approx((2.5f - engine::physics::SWEEP_SKIN) / 5.0f).margin(1e-5f));
	CHECK(hit.Normal.Dot(normal) > 0.9999f);
	CHECK(std::abs(hit.Position.Dot(normal) - 1.0f) < 1e-4f);

	const auto flat = Box(Vector3{0.0f, -1.0f, 0.0f}, Vector3{10.0f, 1.0f, 10.0f});
	const auto nearEdge = Box(Vector3{10.49f, 3.0f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});
	const auto outside = Box(Vector3{10.501f, 3.0f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});
	CHECK(SweepConvex(nearEdge, Vector3{0.0f, -5.0f, 0.0f}, flat).Hit);
	CHECK_FALSE(SweepConvex(outside, Vector3{0.0f, -5.0f, 0.0f}, flat).Hit);
}

TEST_CASE("translation sweep distinguishes a corner graze from disjoint time intervals", "[convexquery]") {
	const auto fixed = Box(Vector3::Zero, Vector3{1.0f, 1.0f, 1.0f});
	const auto grazing = Box(Vector3{-3.0f, 0.0f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});
	const auto missed = Box(Vector3{-3.002f, 0.0f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});
	// The x overlap begins exactly when the y overlap ends. Moving the start
	// two millimetres farther left makes those time intervals disjoint.
	const auto hit = SweepConvex(grazing, Vector3{6.0f, 6.0f, 0.0f}, fixed);
	REQUIRE(hit.Hit);
	CHECK(hit.Fraction == Approx(0.25f).margin(1e-4f));
	CHECK(hit.Position.X == Approx(-1.0f).margin(1e-4f));
	CHECK(hit.Position.Y == Approx(1.0f).margin(1e-4f));
	CHECK_FALSE(SweepConvex(missed, Vector3{6.0f, 6.0f, 0.0f}, fixed).Hit);
}

TEST_CASE("skin-only box edge witnesses stay near the mover on the fixed surface", "[convexquery]") {
	const auto floor = Box(Vector3{0.0f, -1.0f, 0.0f}, Vector3{10.0f, 1.0f, 1'000'000.0f});
	// Both orthogonal gaps are within the skin. The face polygons do not
	// intersect, so the manifold's support fallback would choose a far z corner.
	const auto beside = Box(Vector3{10.5001f, 0.5001f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});
	const auto falling = Box(Vector3{10.5001f, 3.0f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});
	const auto still = SweepConvex(beside, Vector3::Zero, floor);
	const auto motion = SweepConvexMotion(
		falling,
		Vector3{0.0f, -300.0f, 0.0f},
		Vector3::Zero,
		floor,
		Vector3::Zero,
		Vector3::Zero,
		1.0f / 60.0f
	);
	for (const auto &hit : {still, motion}) {
		REQUIRE(hit.Hit);
		CHECK(hit.Position.X == Approx(10.0f).margin(1e-5f));
		CHECK(hit.Position.Y == Approx(0.0f).margin(1e-5f));
		CHECK(std::abs(hit.Position.Z) <= 0.5f);
	}
	CHECK(still.Fraction == 0.0f);
}

TEST_CASE("translation placement permits supporting tangent and separating motion", "[convexquery]") {
	const auto floor = Box(Vector3{0.0f, -1.0f, 0.0f}, Vector3{1'000'000.0f, 1.0f, 1'000'000.0f});
	const auto body = Box(Vector3{0.0f, 0.5f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});
	const auto probe = [&](Vector3 velocity, bool permit) {
		return SweepConvexMotion(
			body, velocity, Vector3::Zero, floor, Vector3::Zero, Vector3::Zero, 1.0f / 60.0f, permit
		);
	};
	CHECK_FALSE(probe(Vector3::XAxis, true).Hit);
	CHECK_FALSE(probe(Vector3::YAxis, true).Hit);
	CHECK(probe(-Vector3::YAxis, true).Hit);
	CHECK(probe(Vector3::XAxis, false).Hit);
	CHECK(probe(Vector3::YAxis, false).Hit);
}

TEST_CASE("a motion sweep finds two bodies crossing between poses", "[convexquery]") {
	const ShapeInstance first = Box(Vector3{-3.0f, 0.0f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});
	const ShapeInstance second = Box(Vector3{3.0f, 0.0f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});

	const ConvexSweep hit = SweepConvexMotion(
		first,
		Vector3{5.0f, 0.0f, 0.0f},
		Vector3::Zero,
		second,
		Vector3{-5.0f, 0.0f, 0.0f},
		Vector3::Zero,
		1.0f
	);
	REQUIRE(hit.Hit);
	CHECK(hit.Fraction == Approx(0.5f).margin(2e-3f));
}

TEST_CASE("a motion sweep finds a moving body against a stopped body", "[convexquery]") {
	const ShapeInstance moving = Box(Vector3{-6.0f, 0.0f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});
	const ShapeInstance stopped = Box(Vector3{2.0f, 0.0f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});
	const ConvexSweep hit = SweepConvexMotion(
		moving,
		Vector3{1200.0f, 0.0f, 0.0f},
		Vector3::Zero,
		stopped,
		Vector3::Zero,
		Vector3::Zero,
		0.8f / 60.0f
	);
	REQUIRE(hit.Hit);
	CHECK(hit.Fraction == Approx(7.0f / 16.0f).margin(2e-3f));
}

TEST_CASE("a motion sweep finds a hit caused only by rotation", "[convexquery]") {
	const ShapeInstance bar = Box(Vector3::Zero, Vector3{0.05f, 2.0f, 0.05f});
	const ShapeInstance target = Box(Vector3{-1.5f, 0.0f, 0.0f}, Vector3{0.1f, 0.1f, 0.1f});

	const ConvexSweep hit = SweepConvexMotion(
		bar, Vector3::Zero, Vector3{0.0f, 0.0f, 2.0f}, target, Vector3::Zero, Vector3::Zero, 1.0f
	);
	REQUIRE(hit.Hit);
	CHECK_FALSE(hit.ConservativeFallback);
	CHECK(hit.Fraction > 0.0f);
	CHECK(hit.Fraction < 1.0f);
}

TEST_CASE("a rotational grazing hit converges without the conservative fallback", "[convexquery]") {
	const ShapeInstance bar = Box(Vector3::Zero, Vector3{0.05f, 2.0f, 0.05f});
	const ShapeInstance target = Box(Vector3{-2.1f, 0.0f, 0.0f}, Vector3{0.1f, 0.1f, 0.1f});
	const ConvexSweep hit = SweepConvexMotion(
		bar, Vector3::Zero, Vector3{0.0f, 0.0f, 2.0f}, target, Vector3::Zero, Vector3::Zero, 1.0f
	);

	REQUIRE(hit.Hit);
	CHECK_FALSE(hit.ConservativeFallback);
}

TEST_CASE("a sweep that misses reports no hit", "[convexquery]") {
	// Past the wall's edge, and moving parallel to it. Both are the answers a
	// caller acts on by leaving the body where the integrator put it.
	const ShapeInstance high = Box(Vector3{0.0f, 20.0f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});
	const ShapeInstance wall = Box(Vector3{4.0f, 0.0f, 0.0f}, Vector3{0.05f, 1.0f, 1.0f});

	CHECK_FALSE(SweepConvex(high, Vector3{20.0f, 0.0f, 0.0f}, wall).Hit);

	const ShapeInstance beside = Box(Vector3{0.0f, 3.0f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});
	CHECK_FALSE(SweepConvex(beside, Vector3{0.0f, 0.0f, 20.0f}, wall).Hit);
}

TEST_CASE("a sweep that stops short of the wall reports no hit", "[convexquery]") {
	// The boundary of the feature. A body that does not reach is a body the
	// ordinary narrow phase handles next tick, and clamping it early would be a
	// body that stops in mid-air.
	const ShapeInstance bullet = Box(Vector3{0.0f, 0.0f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});
	const ShapeInstance wall = Box(Vector3{20.0f, 0.0f, 0.0f}, Vector3{0.05f, 5.0f, 5.0f});

	CHECK_FALSE(SweepConvex(bullet, Vector3{5.0f, 0.0f, 0.0f}, wall).Hit);
}

TEST_CASE("a sweep of a shape already touching reports a hit at zero", "[convexquery]") {
	// What keeps a caller from stepping a body further into whatever it is
	// already inside.
	const ShapeInstance inside = Box(Vector3{4.0f, 0.0f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});
	const ShapeInstance wall = Box(Vector3{4.0f, 0.0f, 0.0f}, Vector3{0.05f, 5.0f, 5.0f});

	const ConvexSweep hit = SweepConvex(inside, Vector3{20.0f, 0.0f, 0.0f}, wall);
	REQUIRE(hit.Hit);
	CHECK(hit.Fraction == Approx(0.0f).margin(1e-3f));
}

TEST_CASE("a sweep with no motion is an overlap question", "[convexquery]") {
	// Answered here rather than by dividing by a zero travel, so a caller does
	// not have to ask two different functions depending on how fast something
	// is going.
	const ShapeInstance touching = Box(Vector3{4.0f, 0.0f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});
	const ShapeInstance wall = Box(Vector3{4.0f, 0.0f, 0.0f}, Vector3{0.05f, 5.0f, 5.0f});
	CHECK(SweepConvex(touching, Vector3::Zero, wall).Hit);

	const ShapeInstance apart = Box(Vector3{0.0f, 0.0f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});
	CHECK_FALSE(SweepConvex(apart, Vector3::Zero, wall).Hit);
}

TEST_CASE("a sweep against a sphere lands where the geometry says", "[convexquery]") {
	// A curved target, so the answer is not a face plane the search could have
	// found by accident. A unit sphere at ten metres and a small box arriving
	// along the axis: contact when the box's leading face reaches nine metres.
	const ShapeInstance pellet = Box(Vector3{0.0f, 0.0f, 0.0f}, Vector3{0.1f, 0.1f, 0.1f});
	const ShapeInstance ball = Sphere(Vector3{10.0f, 0.0f, 0.0f}, 1.0f);

	const ConvexSweep hit = SweepConvex(pellet, Vector3{30.0f, 0.0f, 0.0f}, ball);
	REQUIRE(hit.Hit);
	CHECK(hit.Fraction == Approx(8.9f / 30.0f).margin(3e-3f));
}

TEST_CASE("a sweep never steps past the contact it was called to find", "[convexquery]") {
	// **The property conservative advancement has and a fixed-step search does
	// not.** Every advance is a lower bound on the time of impact, so the answer
	// approaches from before the contact - which means the body is clamped short
	// of the surface rather than a fraction of a millimetre inside it.
	const ShapeInstance wall = Box(Vector3{4.0f, 0.0f, 0.0f}, Vector3{0.25f, 5.0f, 5.0f});

	for (int step = 0; step < 24; step++) {
		const auto height = static_cast<float>(step) * 0.13f - 1.5f;
		const ShapeInstance bullet = Box(Vector3{0.0f, height, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});
		const Vector3 motion{18.0f, 0.0f, 0.0f};

		const ConvexSweep hit = SweepConvex(bullet, motion, wall);
		REQUIRE(hit.Hit);

		// Placed at the reported fraction, the shapes must not be overlapping -
		// which is what "clamped short" means and what the caller relies on.
		const ShapeInstance stopped =
			Box(Vector3{motion.X * hit.Fraction, height, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});
		CHECK_FALSE(PenetrationBetween(stopped, wall).Depth > 1e-3f);
	}
}

// --- sweeping a triangle mesh -------------------------------------------------
//
// **A soup is not convex, so conservative advancement has no answer for one on
// its own.** `Support` reports zero reach for `ShapeKind::Mesh`, which makes a
// mesh behave as a single point at its own frame - so a sweep against terrain
// answered about a point in the middle of it and a bullet went through a
// hillside as if it were not there.
//
// **Every case here puts the triangles somewhere the frame is not**, which is
// what separates the walk from the point it replaced: a mesh whose geometry sits
// on its own origin gives the same answer either way, and the whole failure was
// that the geometry is elsewhere.

namespace {
	// A flat floor of two triangles, four metres square, `height` above the
	// mesh's own origin.
	engine::collision::TriangleMesh Floor(float height) {
		const std::vector<Vector3> points{
			Vector3{-2.0f, height, -2.0f},
			Vector3{2.0f, height, -2.0f},
			Vector3{-2.0f, height, 2.0f},
			Vector3{2.0f, height, 2.0f},
		};
		const std::vector<uint32_t> indices{0, 2, 1, 1, 2, 3};
		return engine::collision::BuildTriangleMesh(points, indices);
	}

	// A wall of two triangles in the YZ plane, `x` from the mesh's own origin.
	engine::collision::TriangleMesh Wall(float x) {
		const std::vector<Vector3> points{
			Vector3{x, -2.0f, -2.0f},
			Vector3{x, 2.0f, -2.0f},
			Vector3{x, -2.0f, 2.0f},
			Vector3{x, 2.0f, 2.0f},
		};
		const std::vector<uint32_t> indices{0, 2, 1, 1, 2, 3};
		return engine::collision::BuildTriangleMesh(points, indices);
	}

	ShapeInstance MeshAt(const engine::collision::TriangleMesh &mesh, const Vector3 &at) {
		return ShapeInstance{
			CFrame(at), Vector3{0.5f, 0.5f, 0.5f}, engine::scene::ShapeKind::Mesh, nullptr, &mesh
		};
	}
}

TEST_CASE("a sweep stops at a triangle and not at the mesh's origin", "[convexquery]") {
	// The wall's triangles stand six metres along X from the mesh's own frame,
	// which is at the origin. A metre cube travelling twenty metres has to stop
	// at the triangles - a version that answered about the frame would stop at
	// half a metre.
	const engine::collision::TriangleMesh wall = Wall(6.0f);
	const ShapeInstance fixed = MeshAt(wall, Vector3::Zero);
	const ShapeInstance bullet = Box(Vector3{0.0f, 0.0f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});

	const ConvexSweep hit = SweepConvex(bullet, Vector3{20.0f, 0.0f, 0.0f}, fixed);
	REQUIRE(hit.Hit);

	// A triangle has no thickness, so the leading face reaches the plane when
	// the centre is at 5.5 - which is 5.5 of the twenty metres.
	CHECK(hit.Fraction == Approx(5.5f / 20.0f).margin(3e-3f));
	CHECK(hit.Normal.X == Approx(-1.0f).margin(5e-2f));
}

TEST_CASE("a sweep lands on a triangle mesh floor", "[convexquery]") {
	// The case a character is: falling onto ground that is a soup rather than a
	// slab. The floor is three metres below the mesh's frame.
	const engine::collision::TriangleMesh floor = Floor(-3.0f);
	const ShapeInstance ground = MeshAt(floor, Vector3::Zero);
	const ShapeInstance falling = Box(Vector3{0.0f, 6.0f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});

	const ConvexSweep hit = SweepConvex(falling, Vector3{0.0f, -20.0f, 0.0f}, ground);
	REQUIRE(hit.Hit);

	// Its underside meets the plane when the centre is at -2.5, which is 8.5 of
	// the twenty metres. The frame it would have stopped at is at 5.5.
	CHECK(hit.Fraction == Approx(8.5f / 20.0f).margin(3e-3f));
	CHECK(hit.Normal.Y == Approx(1.0f).margin(5e-2f));
}

TEST_CASE("a sweep through a mesh's frame with no triangle there misses", "[convexquery]") {
	// **The half that says this is a gather and not a bound.** The body passes
	// straight through the mesh's own origin and through the middle of its
	// bound, and there is no triangle within three metres of either.
	const engine::collision::TriangleMesh floor = Floor(-3.0f);
	const ShapeInstance ground = MeshAt(floor, Vector3::Zero);

	const ShapeInstance across = Box(Vector3{-8.0f, 0.0f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});
	CHECK_FALSE(SweepConvex(across, Vector3{16.0f, 0.0f, 0.0f}, ground).Hit);
}

TEST_CASE("a sweep past the edge of a mesh misses", "[convexquery]") {
	// Beyond where the triangles reach, along the plane they lie in. A bound
	// would still be four metres square here; the triangles are what answer.
	const engine::collision::TriangleMesh floor = Floor(0.0f);
	const ShapeInstance ground = MeshAt(floor, Vector3::Zero);

	const ShapeInstance beside = Box(Vector3{-8.0f, 0.0f, 6.0f}, Vector3{0.5f, 0.5f, 0.5f});
	CHECK_FALSE(SweepConvex(beside, Vector3{16.0f, 0.0f, 0.0f}, ground).Hit);
}

TEST_CASE("a sweep against a mesh takes the earliest triangle", "[convexquery]") {
	// Two walls in one mesh, four metres apart. The walk tests every triangle
	// the swept box overlaps, so the answer has to be the nearer of them rather
	// than whichever the gather listed last.
	const std::vector<Vector3> points{
		Vector3{4.0f, -2.0f, -2.0f},
		Vector3{4.0f, 2.0f, -2.0f},
		Vector3{4.0f, -2.0f, 2.0f},
		Vector3{4.0f, 2.0f, 2.0f},
		Vector3{8.0f, -2.0f, -2.0f},
		Vector3{8.0f, 2.0f, -2.0f},
		Vector3{8.0f, -2.0f, 2.0f},
		Vector3{8.0f, 2.0f, 2.0f},
	};

	// The far wall's triangles are listed *first*, so a walk that kept the last
	// hit rather than the earliest would answer with the far one.
	const std::vector<uint32_t> indices{4, 6, 5, 5, 6, 7, 0, 2, 1, 1, 2, 3};
	const engine::collision::TriangleMesh both = engine::collision::BuildTriangleMesh(points, indices);

	const ShapeInstance fixed = MeshAt(both, Vector3::Zero);
	const ShapeInstance bullet = Box(Vector3{0.0f, 0.0f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f});

	const ConvexSweep hit = SweepConvex(bullet, Vector3{20.0f, 0.0f, 0.0f}, fixed);
	REQUIRE(hit.Hit);
	CHECK(hit.Fraction == Approx(3.5f / 20.0f).margin(3e-3f));
}

TEST_CASE("the furthest point of a cylinder is on it, looking almost along its axis", "[convexquery]") {
	// Nearly all of such a direction's sideways part is rounding.
	ShapeInstance tube{
		CFrame{Vector3{1, 2, 3}} * CFrame::Angles(0.4f, 1.1f, -0.7f),
		Vector3{0.7f, 0.9f, 0},
		ShapeKind::Cylinder
	};
	const Vector3 axis = tube.Frame.VectorToWorldSpace(Vector3::YAxis);
	float highest = 0.0f;
	for (int turn = 0; turn < 4000; turn++) {
		const float tilt = 1e-7f * float(turn % 100);
		const Vector3 aside{std::sin(float(turn)), std::cos(float(turn)), std::sin(2.0f * float(turn))};
		const Vector3 at = SupportPoint(tube, (axis + aside * tilt).Unit()) - tube.Frame.Position;
		highest = std::max(highest, std::abs(at.Dot(axis) - 0.9f));
	}
	CHECK(highest < 1e-5f);
}

TEST_CASE("a ball over a wide lid is as far from it as it hangs", "[convexquery]") {
	// The lid of an ice hall, 57 m wide and off the origin. The walk to the nearest
	// point ran out at metres over some places of it, so a drop onto it missed.
	const Vector3 centre{0.0f, -6.6f, 115.5f};
	const ShapeInstance lid{CFrame{centre}, Vector3{28.6f, 2.2f, 28.6f}, ShapeKind::Cylinder};
	const float top = centre.Y + 2.2f;

	size_t wrong = 0, missed = 0;
	float worst = 0.0f;
	const auto look = [&](const Vector3 &at) {
		const float gap = at.Y - 1.0f - top;
		const ConvexSeparation apart = ClosestPoints(Sphere(at, 1.0f), lid);
		const float off = std::abs((apart.Overlapping ? 0.0f : apart.Distance) - gap);
		worst = std::max(worst, off);
		wrong += off > 0.01f ? 1 : 0;
		missed += SweepConvex(Sphere(at, 1.0f), Vector3{0.0f, -0.6f, 0.0f}, lid).Hit ? 0 : 1;
	};
	// Where a visitor of the hall lost the ground.
	look(Vector3{0.0f, -3.3951075f, 138.99997f});
	for (const float height : {0.004892f, 0.05f, 0.3f})
		for (int ring = 0; ring < 280; ++ring)
			for (int turn = 0; turn < 24; ++turn) {
				const float reach = 0.1f * static_cast<float>(ring);
				const float angle = 6.2831853f * static_cast<float>(turn) / 24.0f;
				look(
					Vector3{
						centre.X + std::cos(angle) * reach,
						top + 1.0f + height,
						centre.Z + std::sin(angle) * reach
					}
				);
			}
	INFO("worst " << worst << " m");
	CHECK(wrong == 0);
	CHECK(missed == 0);
}

TEST_CASE("a sweep over a fine mesh stops where the first of all its triangles is", "[convexquery]") {
	// Rolling ground of small triangles, then a wall, which is what a file lists
	// last. Each way of sweeping has to answer as every triangle asked alone.
	std::vector<Vector3> points;
	std::vector<uint32_t> indices;
	constexpr int SIDE = 48;
	for (int z = 0; z <= SIDE; z++)
		for (int x = 0; x <= SIDE; x++)
			points.push_back(
				{0.25f * float(x) - 6.0f,
				 0.3f * std::sin(float(x) * 0.4f) * std::cos(float(z) * 0.3f),
				 0.25f * float(z) - 6.0f}
			);
	const auto at = [](int x, int z) { return static_cast<uint32_t>(z * (SIDE + 1) + x); };
	for (int z = 0; z < SIDE; z++)
		for (int x = 0; x < SIDE; x++)
			for (const uint32_t index :
				 {at(x, z), at(x, z + 1), at(x + 1, z), at(x + 1, z), at(x, z + 1), at(x + 1, z + 1)})
				indices.push_back(index);
	const auto base = static_cast<uint32_t>(points.size());
	for (const Vector3 &corner : {Vector3{5, -1, -6}, {5, 6, -6}, {5, -1, 6}, {5, 6, 6}})
		points.push_back(corner);
	for (const uint32_t index : {0u, 1u, 2u, 2u, 1u, 3u})
		indices.push_back(base + index);
	const engine::collision::TriangleMesh mesh = engine::collision::BuildTriangleMesh(points, indices);
	const CFrame turned = CFrame{Vector3{3, 1, -2}} * CFrame::Angles(0.2f, 0.9f, -0.1f);
	const ShapeInstance ground{turned, Vector3::Zero, ShapeKind::Mesh, nullptr, &mesh};

	std::vector<engine::collision::TriangleMesh> alone;
	for (size_t index = 0; index < mesh.TriangleCount(); index++) {
		const auto corners = mesh.TriangleAt(index);
		const std::vector<Vector3> three{corners.A, corners.B, corners.C};
		const std::vector<uint32_t> order{0, 1, 2};
		alone.push_back(engine::collision::BuildTriangleMesh(three, order));
	}
	const auto first = [&](auto &&sweep) {
		ConvexSweep best;
		for (const engine::collision::TriangleMesh &one : alone) {
			const ConvexSweep hit =
				sweep(ShapeInstance{turned, Vector3::Zero, ShapeKind::Mesh, nullptr, &one});
			if (hit.Hit && (!best.Hit || hit.Fraction < best.Fraction)) best = hit;
		}
		return best;
	};
	const auto same = [](const ConvexSweep &one, const ConvexSweep &other) {
		return one.Hit == other.Hit && (!one.Hit || (one.Fraction == other.Fraction));
	};

	// Along the ground and into the wall at its end.
	const auto placed = [&](const Vector3 &local) { return turned.PointToWorldSpace(local); };
	const auto along = [&](const Vector3 &local) { return turned.VectorToWorldSpace(local); };
	const ConvexSweep wall = SweepConvex(Sphere(placed({-5, 1.2f, 0}), 0.5f), along({12, 0, 0}), ground);
	REQUIRE(wall.Hit);
	CHECK(wall.Fraction == Approx(9.5f / 12.0f).margin(1e-3f));

	uint32_t seed = 9;
	const auto between = [&](float low, float high) {
		seed = seed * 1664525u + 1013904223u;
		return low + (high - low) * float(seed >> 8) / float(1u << 24);
	};
	int landed = 0;
	for (int turn = 0; turn < 60; turn++) {
		CAPTURE(turn);
		const Vector3 from{between(-6, 4), between(0.9f, 3), between(-5, 5)};
		const Vector3 motion{between(-8, 8), between(-4, 1), between(-8, 8)};
		const CFrame tilt = CFrame::Angles(between(-1, 1), between(-1, 1), between(-1, 1));
		const ShapeInstance moving =
			turn % 2 == 0 ? Sphere(placed(from), 0.5f) : Box(placed(from), {0.6f, 0.3f, 0.4f}, tilt);
		const Vector3 spin{between(-2, 2), between(-2, 2), between(-2, 2)};
		const auto straight = [&](const ShapeInstance &fixed) {
			return SweepConvex(moving, along(motion), fixed);
		};
		const auto turning = [&](const ShapeInstance &fixed) {
			return SweepConvexMotion(moving, along(motion), spin, fixed, {}, {}, 1.0f);
		};
		CHECK(same(straight(ground), first(straight)));
		CHECK(same(turning(ground), first(turning)));
		landed += straight(ground).Hit;
	}
	CHECK(landed > 20);
}

TEST_CASE("a triangle a round path is said to miss is one the sweep misses", "[convexquery]") {
	// The proof stands in for the search, so the search is asked each time it is given.
	uint32_t seed = 41;
	const auto between = [&](float low, float high) {
		seed = seed * 1664525u + 1013904223u;
		return low + (high - low) * float(seed >> 8) / float(1u << 24);
	};
	const auto point = [&](float reach) {
		return Vector3{between(-reach, reach), between(-reach, reach), between(-reach, reach)};
	};
	int proved = 0, met = 0, wrong = 0;
	for (int turn = 0; turn < 20000; turn++) {
		// Near the world's zero, and out where a float is a tenth of a millimetre.
		const Vector3 away = turn % 3 == 0 ? Vector3{1500.0f, -40.0f, 900.0f} : Vector3{};
		const CFrame tilt = CFrame::Angles(between(-1, 1), between(-3, 3), between(-1, 1));
		const CFrame placed = CFrame{away} * (turn % 2 == 0 ? CFrame{} : tilt);

		// Small triangles as fine ground has them, and some far wider than the shape.
		const float size = turn % 5 == 0 ? 30.0f : 0.6f;
		const Vector3 middle = point(2.5f);
		const std::vector<Vector3> corners{middle + point(size), middle + point(size), middle + point(size)};
		const std::vector<uint32_t> order{0, 1, 2};
		const engine::collision::TriangleMesh mesh = engine::collision::BuildTriangleMesh(corners, order);
		if (mesh.TriangleCount() != 1) continue;

		const bool upright = turn % 4 < 2;
		const ShapeInstance moving =
			turn % 4 == 3
				? Sphere(away, 1.0f)
				: ShapeInstance{
					  upright ? CFrame{away} : CFrame{away} * tilt, {1.0f, 1.5f, 1.0f}, ShapeKind::Capsule
				  };
		const Vector3 motion = turn % 7 == 0 ? Vector3{} : point(turn % 2 == 0 ? 0.3f : 5.0f);
		const float length = motion.Magnitude();
		const float reach = turn % 6 == 0 ? length * between(0, 1) : length;

		const ShapeInstance soup{placed, Vector3::Zero, ShapeKind::Mesh, nullptr, &mesh};
		engine::collision::ConvexHull hull;
		engine::physics::FillTriangleHull(mesh, 0, hull);
		const ConvexSweep hit = SweepConvex(
			moving, motion, ShapeInstance{placed, Vector3::Zero, ShapeKind::Hull, &hull, nullptr}
		);
		const bool reached = hit.Hit && hit.Fraction * length <= reach;
		met += reached;
		if (engine::physics::RoundPath(moving, motion, soup).Arrival(mesh.TriangleAt(0)) <= reach) continue;
		proved++;
		if (reached) {
			wrong++;
			UNSCOPED_INFO("turn " << turn << " fraction " << hit.Fraction << " reach " << reach);
		}
	}
	CHECK(wrong == 0);
	CHECK(met > 1000);
	CHECK(proved > 1000);

	// Any other shape is left to the sweep.
	const std::vector<Vector3> far{{50, 0, 0}, {51, 0, 0}, {50, 0, 1}};
	const std::vector<uint32_t> order{0, 1, 2};
	const engine::collision::TriangleMesh mesh = engine::collision::BuildTriangleMesh(far, order);
	const ShapeInstance soup{CFrame{}, Vector3::Zero, ShapeKind::Mesh, nullptr, &mesh};
	const ShapeInstance box = Box(Vector3{}, {1, 1, 1});
	CHECK(engine::physics::RoundPath(box, {1, 0, 0}, soup).Arrival(mesh.TriangleAt(0)) == 0.0f);
}

TEST_CASE("a capsule over fine ground looks at few of the triangles round it", "[convexquery]") {
	// Half a metre a cell on a slope of 30 degrees: what a character walks on. The cost of
	// a sweep is the triangles it can meet before the one that stops it.
	std::vector<Vector3> points;
	std::vector<uint32_t> indices;
	constexpr int SIDE = 24;
	for (int z = 0; z <= SIDE; z++)
		for (int x = 0; x <= SIDE; x++)
			points.push_back({0.5f * float(x) - 6.0f, 0.2887f * float(x) - 3.4644f, 0.5f * float(z) - 6.0f});
	const auto at = [](int x, int z) { return static_cast<uint32_t>(z * (SIDE + 1) + x); };
	for (int z = 0; z < SIDE; z++)
		for (int x = 0; x < SIDE; x++)
			for (const uint32_t index :
				 {at(x, z), at(x, z + 1), at(x + 1, z), at(x + 1, z), at(x, z + 1), at(x + 1, z + 1)})
				indices.push_back(index);
	const engine::collision::TriangleMesh mesh = engine::collision::BuildTriangleMesh(points, indices);
	const ShapeInstance ground{CFrame{}, Vector3::Zero, ShapeKind::Mesh, nullptr, &mesh};
	// A radius over the slope and half a centimetre, as the snap leaves it.
	const float up = 1.005f * std::hypot(1.0f, 0.5774f) + 1.5f;
	const ShapeInstance body{
		CFrame{Vector3{0.1f, 0.0577f + up, 0.1f}}, {1.0f, 1.5f, 1.0f}, ShapeKind::Capsule
	};
	for (const Vector3 &motion :
		 {Vector3{0.27f, 0, 0}, Vector3{-0.27f, 0, 0}, Vector3{0, 0, 0.27f}, Vector3{0, -0.6f, 0}}) {
		const engine::physics::RoundPath path(body, motion, ground);
		const ConvexSweep stop = SweepConvex(body, motion, ground);
		const float reach = (stop.Hit ? stop.Fraction : 1.0f) * motion.Magnitude();
		size_t left = 0;
		for (size_t index = 0; index < mesh.TriangleCount(); index++)
			left += path.Arrival(mesh.TriangleAt(index)) <= reach ? 1 : 0;
		CAPTURE(motion.X, motion.Y, motion.Z, left);
		CHECK(left <= 8);
	}
}
