#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Contacts.hpp>
#include <engine/physics/NarrowPhase.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/testing/Suite.hpp>

// Private: the six pair functions are the unit under test here. Putting a known
// answer against one pair directly is the only way to tell a wrong normal
// inside a pair from a wrong flip in the dispatcher, and the two failures look
// identical from outside the module.
#include "ContactPairs.hpp"
#include "PipelineInternals.hpp"
#include "ShapeSupport.hpp"
#include "fixtures/CellSizeJobs.hpp"
#include "fixtures/CellSizeParity.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

TEST_SUITE_ID("engine.physics.narrowphase")
TEST_TIER("fast")
// The pairs it turns into manifolds, and the ordering both agree on.
TEST_DEPENDS("engine.physics.broadphase")
// The manifold and event types this step fills in.
TEST_DEPENDS("engine.physics.contacts")
// `Collider::Extent` means what `Shapes.hpp` says, and every pair function
// reads it that way.
TEST_DEPENDS("engine.physics.shapes")
// ShapeKind is closed at three, which is what makes six pairs the whole set.
TEST_DEPENDS("engine.scene.enums")

using Catch::Approx;
using engine::core::CFrame;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::physics::BoxBox;
using engine::physics::BoxCylinder;
using engine::physics::BoxSphere;
using engine::physics::BroadPhase;
using engine::physics::ContactBetween;
using engine::physics::ContactManifold;
using engine::physics::ContactSolution;
using engine::physics::CylinderCylinder;
using engine::physics::NARROW_GRAIN;
using engine::physics::NarrowPhase;
using engine::physics::PhysicsWorld;
using engine::physics::PipelineInternals;
using engine::physics::PreparePhysicsWorld;
using engine::physics::ShapeInstance;
using engine::physics::SphereCylinder;
using engine::physics::SphereSphere;
using engine::physics::SyncBroadphase;
using engine::scene::Collider;
using engine::scene::Motion;
using engine::scene::ShapeKind;
using engine::scene::Transform;

namespace {
	constexpr float QUARTER_TURN = 1.5707963268f;
	constexpr float SIXTH_TURN = 0.5235987756f; // 30 degrees

	ShapeInstance Box(const Vector3 &position, const Vector3 &extent, const CFrame &rotation = CFrame{}) {
		return ShapeInstance{CFrame{position, rotation.Rotation()}, extent, ShapeKind::Box};
	}

	// The full SAT axis set remains the reference for removing redundant identity-box axes.
	std::array<engine::physics::AxisCandidate, 15>
	FullBoxAxes(const ShapeInstance &first, const ShapeInstance &second) {
		std::array<engine::physics::AxisCandidate, 15> axes;
		size_t count = 0;
		for (size_t index = 0; index < 3; index++)
			axes[count++] = {first.Axis[index], true};
		for (size_t index = 0; index < 3; index++)
			axes[count++] = {second.Axis[index], true};
		for (size_t left = 0; left < 3; left++)
			for (size_t right = 0; right < 3; right++)
				axes[count++] = {first.Axis[left].Cross(second.Axis[right]), false};
		return axes;
	}

	std::vector<uint64_t> AxisWords(const engine::physics::AxisChoice &choice) {
		using engine::physics::testing::Append;
		std::vector<uint64_t> words;
		Append(words, choice.Normal);
		Append(words, choice.Depth);
		words.push_back(choice.Touching);
		return words;
	}

	std::vector<uint64_t> SolutionWords(const ContactSolution &solution) {
		using engine::physics::testing::Append;
		std::vector<uint64_t> words;
		words.reserve(5 + ContactManifold::MAXIMUM_POINTS * 5);
		words.push_back(solution.Touching);
		words.push_back(solution.PointCount);
		Append(words, solution.Normal);
		// Inactive slots are initialized too. Compare their bits without reading struct padding.
		for (size_t point = 0; point < ContactManifold::MAXIMUM_POINTS; point++) {
			Append(words, solution.Positions[point]);
			Append(words, solution.Penetrations[point]);
			words.push_back(solution.Features[point]);
		}
		return words;
	}

	void CheckBoxSatParity(
		const ShapeInstance &first, const ShapeInstance &second, size_t sample, bool canonical = false
	) {
		CAPTURE(sample);
		const auto axes = FullBoxAxes(first, second);
		const auto choice = engine::physics::LeastOverlap(first, second, axes.data(), axes.size());
		if (canonical) {
			const auto faceChoice = engine::physics::LeastOverlap(first, second, axes.data(), 3);
			CHECK(AxisWords(faceChoice) == AxisWords(choice));
		}
		const auto expected = SolutionWords(
			choice.Touching ? engine::physics::ManifoldBetween(first, second, choice.Normal, choice.Depth)
							: ContactSolution{}
		);
		const auto actual = SolutionWords(BoxBox(first, second));
		CHECK(actual == expected);
		engine::physics::testing::DumpWords("box-sat", sample, 0, "solution", actual);
	}

	ShapeInstance Sphere(const Vector3 &position, float radius) {
		return ShapeInstance{CFrame{position}, Vector3{radius, 0.0f, 0.0f}, ShapeKind::Sphere};
	}

	ShapeInstance
	Cylinder(const Vector3 &position, float radius, float halfHeight, const CFrame &rotation = CFrame{}) {
		return ShapeInstance{
			CFrame{position, rotation.Rotation()}, Vector3{radius, halfHeight, 0.0f}, ShapeKind::Cylinder
		};
	}

	ShapeInstance
	Capsule(const Vector3 &position, float radius, float halfSegment, const CFrame &rotation = CFrame{}) {
		return ShapeInstance{
			CFrame{position, rotation.Rotation()}, Vector3{radius, halfSegment, 0.0f}, ShapeKind::Capsule
		};
	}

	// The deepest penetration in a solution, which is the number a known-answer
	// case is stated in.
	float DeepestOf(const ContactSolution &solution) {
		float deepest = 0.0f;
		for (size_t index = 0; index < solution.PointCount; index++) {
			deepest = solution.Penetrations[index] > deepest ? solution.Penetrations[index] : deepest;
		}
		return deepest;
	}

	void CheckNormal(const Vector3 &normal, const Vector3 &expected) {
		CHECK(normal.X == Approx(expected.X).margin(1e-4));
		CHECK(normal.Y == Approx(expected.Y).margin(1e-4));
		CHECK(normal.Z == Approx(expected.Z).margin(1e-4));
	}

	Entity Place(Store &store, const Vector3 &position, const Collider &collider, bool moving) {
		const Entity entity = store.Create();
		store.Set<Transform>(entity, Transform{CFrame{position}});
		store.Set<Collider>(entity, collider);
		if (moving) {
			store.Set<Motion>(entity, Motion{});
		}
		return entity;
	}

	Collider Shaped(ShapeKind shape, const Vector3 &extent, bool trigger = false) {
		Collider collider;
		collider.Shape = shape;
		collider.Extent = extent;
		collider.Trigger = trigger;
		return collider;
	}

	void Step(Store &store) {
		SyncBroadphase(store);
		BroadPhase(store);
		NarrowPhase(store);
	}

	engine::physics::PersistentContactBatchStats PersistentStats(PhysicsWorld &world) {
		engine::physics::PersistentContactBatchStats total;
		for (const auto &batch : PipelineInternals::PersistentManifoldBatchStatsOf(world)) {
			total.Reused += batch.Reused;
			total.Rebuilt += batch.Rebuilt;
			total.Rejected += batch.Rejected;
		}
		return total;
	}
}

TEST_CASE("capsules use the general convex contact path", "[physics][narrowphase]") {
	const ContactSolution sphereTouch =
		ContactBetween(Sphere(Vector3::Zero, 0.5f), Capsule(Vector3{0.8f, 0.0f, 0.0f}, 0.5f, 1.0f));
	REQUIRE(sphereTouch.Touching);
	CHECK(DeepestOf(sphereTouch) == Approx(0.2f).margin(2e-3));
	CHECK(sphereTouch.Normal.X > 0.999f);
	CHECK(std::abs(sphereTouch.Normal.Y) < 2e-3f);
	CHECK(std::abs(sphereTouch.Normal.Z) < 2e-3f);

	const ContactSolution capsuleTouch =
		ContactBetween(Capsule(Vector3::Zero, 0.5f, 1.0f), Capsule(Vector3{0.8f, 0.0f, 0.0f}, 0.5f, 1.0f));
	REQUIRE(capsuleTouch.Touching);
	CHECK(DeepestOf(capsuleTouch) == Approx(0.2f).margin(2e-3));

	CHECK_FALSE(
		ContactBetween(Sphere(Vector3::Zero, 0.5f), Capsule(Vector3{1.2f, 0.0f, 0.0f}, 0.5f, 1.0f)).Touching
	);
}

// --- the six, each with a known answer ---------------------------------------
//
// Stated as a depth and a normal rather than as a point count, because those
// two are what the solver acts on and what a sign mistake changes. Every case
// puts the second shape on the positive side of the first, so the expected
// normal is a positive axis in every one of the six - which makes a flipped
// pair unmissable in the diff.

TEST_CASE("box against box has a known depth and normal", "[physics][narrowphase]") {
	const ContactSolution solution = BoxBox(
		Box(Vector3::Zero, Vector3{0.5f, 0.5f, 0.5f}),
		Box(Vector3{0.9f, 0.0f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f})
	);

	REQUIRE(solution.Touching);
	CheckNormal(solution.Normal, Vector3::XAxis);
	CHECK(DeepestOf(solution) == Approx(0.1f).margin(1e-4));
}

TEST_CASE("canonical box bases preserve full SAT contact bits", "[physics][narrowphase][box-sat-parity]") {
	using engine::physics::testing::Append;
	const auto identity = Box(Vector3::Zero, Vector3{0.5f, 0.5f, 0.5f});
	std::vector<uint64_t> actualBasis;
	std::vector<uint64_t> expectedBasis;
	for (const Vector3 &axis : identity.Axis)
		Append(actualBasis, axis);
	for (const Vector3 &axis : {Vector3::XAxis, Vector3::YAxis, Vector3::ZAxis})
		Append(expectedBasis, axis);
	REQUIRE(actualBasis == expectedBasis);

	const float beforeTouch = std::nextafter(1.0f, 0.0f);
	const float afterTouch = std::nextafter(1.0f, std::numeric_limits<float>::infinity());
	const std::array origins{
		Vector3::Zero,
		Vector3{-0.0f, -0.0f, -0.0f},
		Vector3{65'536.0f, -65'536.0f, 65'536.0f},
		Vector3{16'777'216.0f, -16'777'216.0f, 16'777'216.0f},
	};
	const std::array extents{
		Vector3{0.5f, 0.5f, 0.5f},
		Vector3{1.0f, 2.0f, 3.0f},
		Vector3{0.0f, 0.5f, 0.5f},
		Vector3{0.5f, 0.0f, 0.0f},
		Vector3{-0.0f, -0.0f, -0.0f},
		Vector3{1.0e-20f, 1.0e-20f, 1.0e-20f},
	};
	const std::array offsets{
		Vector3::Zero,
		Vector3{-0.0f, -0.0f, -0.0f},
		Vector3{0.5f, 0.5f, 0.5f},
		Vector3{-0.5f, -0.5f, -0.5f},
		Vector3{1.0f, 1.0f, 1.0f},
		Vector3{-1.0f, -1.0f, -1.0f},
		Vector3{beforeTouch, 0.0f, 0.0f},
		Vector3{1.0f, 0.0f, 0.0f},
		Vector3{afterTouch, 0.0f, 0.0f},
		Vector3{-beforeTouch, -0.0f, -0.0f},
		Vector3{-1.0f, -0.0f, -0.0f},
		Vector3{-afterTouch, -0.0f, -0.0f},
		Vector3{0.0f, beforeTouch, 0.0f},
		Vector3{0.0f, 1.0f, 0.0f},
		Vector3{0.0f, afterTouch, 0.0f},
		Vector3{0.0f, 0.0f, beforeTouch},
		Vector3{0.0f, 0.0f, 1.0f},
		Vector3{0.0f, 0.0f, afterTouch},
		Vector3{0.25f, -0.75f, 0.5f},
		Vector3{2.0f, 2.0f, 2.0f},
	};
	size_t sample = 0;
	for (const Vector3 &origin : origins)
		for (const Vector3 &firstExtent : extents)
			for (const Vector3 &secondExtent : extents)
				for (const Vector3 &offset : offsets) {
					const auto first = Box(origin, firstExtent);
					const auto second = Box(origin + offset, secondExtent);
					CheckBoxSatParity(first, second, sample++, true);
					CheckBoxSatParity(second, first, sample++, true);
				}
}

TEST_CASE("noncanonical box bases retain full SAT contact bits", "[physics][narrowphase][box-sat-parity]") {
	const auto first = Box(Vector3::Zero, Vector3{0.5f, 0.5f, 0.5f});
	size_t sample = 1'000'000;
	for (const CFrame &rotation :
		 {CFrame::Angles(1.0e-7f, -1.0e-7f, 1.0e-7f),
		  CFrame::Angles(0.3f, 0.7f, 0.2f),
		  CFrame::Angles(QUARTER_TURN, 0.0f, 0.0f)}) {
		const auto second = Box(Vector3{0.5f, 0.25f, -0.5f}, Vector3{0.5f, 0.5f, 0.5f}, rotation);
		CheckBoxSatParity(first, second, sample++);
		CheckBoxSatParity(second, first, sample++);
	}
	// Inspect stored bases independently of the quaternion, including every zero sign.
	for (size_t axis = 0; axis < 3; axis++)
		for (size_t component = 0; component < 3; component++) {
			auto second = Box(Vector3{0.5f, -0.0f, 0.5f}, Vector3{0.5f, 0.5f, 0.5f});
			float &value = component == 0 ? second.Axis[axis].X
										  : (component == 1 ? second.Axis[axis].Y : second.Axis[axis].Z);
			value = -value;
			CheckBoxSatParity(first, second, sample++);
			CheckBoxSatParity(second, first, sample++);
		}
	const float infinity = std::numeric_limits<float>::infinity();
	const float nan = std::numeric_limits<float>::quiet_NaN();
	const float maximum = std::numeric_limits<float>::max();
	for (const Vector3 &extent :
		 {Vector3{-0.5f, 0.5f, 0.5f}, Vector3{infinity, 0.5f, 0.5f}, Vector3{nan, 0.5f, 0.5f}}) {
		const auto second = Box(Vector3{0.5f, 0.25f, 0.5f}, extent);
		CheckBoxSatParity(first, second, sample++);
		CheckBoxSatParity(second, first, sample++);
	}
	for (const Vector3 &position : {Vector3{infinity, 0.0f, 0.0f}, Vector3{nan, 0.0f, 0.0f}})
		CheckBoxSatParity(first, Box(position, first.Extent), sample++);
	const auto huge = Box(Vector3::Zero, Vector3{maximum, 1.0f, 1.0f});
	CheckBoxSatParity(huge, huge, sample++);
	const auto positive = Box(Vector3{maximum, 0.0f, 0.0f}, first.Extent);
	const auto negative = Box(Vector3{-maximum, 0.0f, 0.0f}, first.Extent);
	CheckBoxSatParity(positive, negative, sample++);
	CheckBoxSatParity(negative, positive, sample++);
}

TEST_CASE("box against sphere has a known depth and normal", "[physics][narrowphase]") {
	// Closest point on the box is its +X face at 0.5; the centre is 0.3 beyond
	// it, so a radius of 0.5 overlaps by 0.2.
	const ContactSolution solution =
		BoxSphere(Box(Vector3::Zero, Vector3{0.5f, 0.5f, 0.5f}), Sphere(Vector3{0.8f, 0.0f, 0.0f}, 0.5f));

	REQUIRE(solution.Touching);
	CheckNormal(solution.Normal, Vector3::XAxis);
	REQUIRE(solution.PointCount == 1);
	CHECK(solution.Penetrations[0] == Approx(0.2f).margin(1e-4));

	// On the surface of the *second* shape, which is the sphere. A point on the
	// box's face instead would be 0.2 further along the normal and would read
	// as correct in every drawing of it.
	CHECK(solution.Positions[0].X == Approx(0.3f).margin(1e-4));
}

TEST_CASE("box against cylinder has a known depth and normal", "[physics][narrowphase]") {
	const ContactSolution solution = BoxCylinder(
		Box(Vector3::Zero, Vector3{0.5f, 0.5f, 0.5f}), Cylinder(Vector3{0.0f, 0.9f, 0.0f}, 0.5f, 0.5f)
	);

	REQUIRE(solution.Touching);
	CheckNormal(solution.Normal, Vector3::YAxis);
	CHECK(DeepestOf(solution) == Approx(0.1f).margin(1e-4));

	// A cap against a face is a whole disc of contact, so it must not come back
	// as one point - that is the manifold a resting cylinder cannot stand on.
	CHECK(solution.PointCount > 1);
}

TEST_CASE("sphere against sphere has a known depth and normal", "[physics][narrowphase]") {
	const ContactSolution solution =
		SphereSphere(Sphere(Vector3::Zero, 1.0f), Sphere(Vector3{1.5f, 0.0f, 0.0f}, 1.0f));

	REQUIRE(solution.Touching);
	CheckNormal(solution.Normal, Vector3::XAxis);
	REQUIRE(solution.PointCount == 1);
	CHECK(solution.Penetrations[0] == Approx(0.5f).margin(1e-4));
	CHECK(solution.Positions[0].X == Approx(0.5f).margin(1e-4));
}

TEST_CASE("sphere against cylinder has a known depth and normal", "[physics][narrowphase]") {
	// The sphere sits under the cylinder's flat end. Nearest point of the
	// cylinder is its bottom cap at y = 0.2, which is 0.2 from the sphere's
	// centre, so a radius of 0.5 overlaps by 0.3.
	const ContactSolution solution =
		SphereCylinder(Sphere(Vector3::Zero, 0.5f), Cylinder(Vector3{0.0f, 1.2f, 0.0f}, 1.0f, 1.0f));

	REQUIRE(solution.Touching);
	CheckNormal(solution.Normal, Vector3::YAxis);
	REQUIRE(solution.PointCount == 1);
	CHECK(solution.Penetrations[0] == Approx(0.3f).margin(1e-4));
	CHECK(solution.Positions[0].Y == Approx(0.2f).margin(1e-4));
}

TEST_CASE("cylinder against cylinder has a known depth and normal", "[physics][narrowphase]") {
	const ContactSolution solution = CylinderCylinder(
		Cylinder(Vector3::Zero, 0.5f, 0.5f), Cylinder(Vector3{0.0f, 0.9f, 0.0f}, 0.5f, 0.5f)
	);

	REQUIRE(solution.Touching);
	CheckNormal(solution.Normal, Vector3::YAxis);
	CHECK(DeepestOf(solution) == Approx(0.1f).margin(1e-4));
	CHECK(solution.PointCount > 1);
}

TEST_CASE("a pair that does not overlap reports not touching", "[physics][narrowphase]") {
	// **Not touching is a result and not a failure to decide.** Each of the six
	// has to be able to say no, and the separated case is the one a solution
	// left default-constructed would pass by accident - so every one of them is
	// also checked for a zero point count.
	const ContactSolution pairs[] = {
		BoxBox(
			Box(Vector3::Zero, Vector3{0.5f, 0.5f, 0.5f}),
			Box(Vector3{2.0f, 0.0f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f})
		),
		BoxSphere(Box(Vector3::Zero, Vector3{0.5f, 0.5f, 0.5f}), Sphere(Vector3{2.0f, 0.0f, 0.0f}, 0.5f)),
		BoxCylinder(
			Box(Vector3::Zero, Vector3{0.5f, 0.5f, 0.5f}), Cylinder(Vector3{0.0f, 3.0f, 0.0f}, 0.5f, 0.5f)
		),
		SphereSphere(Sphere(Vector3::Zero, 1.0f), Sphere(Vector3{2.5f, 0.0f, 0.0f}, 1.0f)),
		SphereCylinder(Sphere(Vector3::Zero, 0.5f), Cylinder(Vector3{0.0f, 3.0f, 0.0f}, 1.0f, 1.0f)),
		CylinderCylinder(
			Cylinder(Vector3::Zero, 0.5f, 0.5f), Cylinder(Vector3{0.0f, 3.0f, 0.0f}, 0.5f, 0.5f)
		),
	};

	for (const ContactSolution &solution : pairs) {
		CHECK_FALSE(solution.Touching);
		CHECK(solution.PointCount == 0);
	}
}

// --- the convention ----------------------------------------------------------

TEST_CASE("the dispatcher flips exactly once", "[physics][narrowphase]") {
	// `ContactBetween` takes its shapes in entity order and the pair functions
	// take theirs in shape order, so half of all pairs are called reversed.
	// Asking the same geometry both ways round has to give exactly opposite
	// normals and the same depth - a flip that also moved the points to the
	// wrong surface, or one applied twice, fails here.
	const ShapeInstance box = Box(Vector3::Zero, Vector3{0.5f, 0.5f, 0.5f});
	const ShapeInstance sphere = Sphere(Vector3{0.8f, 0.0f, 0.0f}, 0.5f);

	const ContactSolution forward = ContactBetween(box, sphere);
	const ContactSolution reversed = ContactBetween(sphere, box);

	REQUIRE(forward.Touching);
	REQUIRE(reversed.Touching);
	CheckNormal(forward.Normal, Vector3::XAxis);
	CheckNormal(reversed.Normal, -Vector3::XAxis);
	CHECK(forward.Penetrations[0] == Approx(reversed.Penetrations[0]).margin(1e-4));

	// Points sit on the second shape either way round: on the sphere at 0.3
	// going forward, on the box's face at 0.5 coming back.
	CHECK(forward.Positions[0].X == Approx(0.3f).margin(1e-4));
	CHECK(reversed.Positions[0].X == Approx(0.5f).margin(1e-4));
}

TEST_CASE("every pair puts its points on the second shape", "[physics][narrowphase]") {
	// The relation the flip depends on: the point on the first shape is the
	// point on the second, one penetration further along the normal. If a pair
	// function reported the other surface, this is the case that says so
	// before the solver starts pushing from the wrong place.
	const ShapeInstance first = Sphere(Vector3::Zero, 1.0f);
	const ShapeInstance second = Sphere(Vector3{1.5f, 0.0f, 0.0f}, 1.0f);

	const ContactSolution solution = SphereSphere(first, second);
	REQUIRE(solution.PointCount == 1);

	const Vector3 onFirst = solution.Positions[0] + solution.Normal * solution.Penetrations[0];
	CHECK(onFirst.X == Approx(1.0f).margin(1e-4));
}

// --- the multi-point manifold -------------------------------------------------

TEST_CASE("a box resting flat on a box gives four points", "[physics][narrowphase]") {
	// **The reason box-box needs clipping at all.** One point is one
	// constraint: the box pivots about it and rocks, and the rocking never
	// damps because every tick is a fresh single constraint. Four points hold
	// it against translation and both rotations.
	const ContactSolution solution = BoxBox(
		Box(Vector3::Zero, Vector3{4.0f, 0.5f, 4.0f}),
		Box(Vector3{0.0f, 0.95f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f})
	);

	REQUIRE(solution.Touching);
	CheckNormal(solution.Normal, Vector3::YAxis);
	CHECK(solution.PointCount == ContactManifold::MAXIMUM_POINTS);

	// All four at the same depth, which is what "resting flat" means and what
	// keeps the solver from tipping it.
	for (size_t index = 1; index < solution.PointCount; index++) {
		CHECK(solution.Penetrations[index] == Approx(solution.Penetrations[0]).margin(1e-4));
	}

	// And spread out rather than piled up: four points at one place is four
	// copies of one constraint.
	float widest = 0.0f;
	for (size_t index = 1; index < solution.PointCount; index++) {
		const float distance = (solution.Positions[index] - solution.Positions[0]).Magnitude();
		widest = distance > widest ? distance : widest;
	}
	CHECK(widest > 0.9f);
}

TEST_CASE("a box corner into a face gives one point", "[physics][narrowphase]") {
	// The other end of the same machinery. A box tipped onto a corner really
	// does touch at one place, and reporting four there would invent three
	// constraints - which reads as a box that refuses to topple.
	const ContactSolution solution = BoxBox(
		Box(Vector3::Zero, Vector3{4.0f, 0.5f, 4.0f}),
		Box(Vector3{0.0f, 1.32f, 0.0f}, Vector3{0.5f, 0.5f, 0.5f}, CFrame::Angles(0.6f, 0.7f, 0.5f))
	);

	REQUIRE(solution.Touching);
	CHECK(solution.PointCount == 1);
}

// --- the two cylinder cases the design names ---------------------------------

TEST_CASE("the cylinder disc-edge case is one rim point", "[physics][narrowphase]") {
	// **Budgeted for, not discovered.** A tilted cylinder meets a floor on the
	// edge of its disc - not on the cap, not on the barrel - and the contact is
	// a single point of the rim. A cap-shaped answer here would plant four
	// points in the air, and the cylinder would stand up on nothing.
	//
	// Tilted 30 degrees, so the lowest rim point is
	// 2*cos(30) + 1*sin(30) = 2.2320 below the centre. Placed for a 0.05
	// overlap with a floor whose top face is at 0.5.
	const float lowest = 2.0f * std::cos(SIXTH_TURN) + 1.0f * std::sin(SIXTH_TURN);
	const ContactSolution solution = BoxCylinder(
		Box(Vector3::Zero, Vector3{5.0f, 0.5f, 5.0f}),
		Cylinder(Vector3{0.0f, 0.45f + lowest, 0.0f}, 1.0f, 2.0f, CFrame::Angles(0.0f, 0.0f, SIXTH_TURN))
	);

	REQUIRE(solution.Touching);
	CheckNormal(solution.Normal, Vector3::YAxis);
	CHECK(solution.PointCount == 1);
	CHECK(solution.Penetrations[0] == Approx(0.05f).margin(1e-3));

	// The point is the rim vertex nearest the floor: on the floor's surface,
	// and exactly one radius out from the barrel's axis. A cap-shaped answer
	// would put it at the centre of the disc, which is a whole radius above the
	// floor and a whole radius off the rim.
	CHECK(solution.Positions[0].Y == Approx(0.45f).margin(1e-3));

	const Vector3 axis = Vector3{-std::sin(SIXTH_TURN), std::cos(SIXTH_TURN), 0.0f};
	const Vector3 offset = solution.Positions[0] - Vector3{0.0f, 0.45f + lowest, 0.0f};
	const Vector3 radial = offset - axis * offset.Dot(axis);
	CHECK(radial.Magnitude() == Approx(1.0f).margin(1e-3));
}

TEST_CASE("the cylinder parallel-axis case gives two points", "[physics][narrowphase]") {
	// **The degenerate case, and it is degenerate in a specific way**: two
	// parallel barrels have no unique closest pair of points, so a
	// closest-point answer picks an arbitrary one of a whole line and the
	// cylinder rolls in place forever. Clipping the overlapping stretch of the
	// two lines is what gives it two points and holds it still.
	const CFrame lying = CFrame::Angles(0.0f, 0.0f, QUARTER_TURN);
	const ContactSolution solution = CylinderCylinder(
		Cylinder(Vector3::Zero, 0.5f, 2.0f, lying), Cylinder(Vector3{0.0f, 0.9f, 0.0f}, 0.5f, 2.0f, lying)
	);

	REQUIRE(solution.Touching);
	CheckNormal(solution.Normal, Vector3::YAxis);
	CHECK(solution.PointCount == 2);
	CHECK(DeepestOf(solution) == Approx(0.1f).margin(1e-4));

	// Two points at the two ends of the shared stretch, four metres apart -
	// the whole length of both barrels, because they are lying exactly on top
	// of each other.
	const float spread = (solution.Positions[1] - solution.Positions[0]).Magnitude();
	CHECK(spread == Approx(4.0f).margin(1e-3));
}

TEST_CASE("two crossed cylinders meet at one point", "[physics][narrowphase]") {
	// The other half of the barrel-barrel case, and the one the parallel branch
	// must not swallow: crossed barrels really do touch at a single place, and
	// the axis that finds it is the cross product the parallel case makes
	// degenerate.
	const ContactSolution solution = CylinderCylinder(
		Cylinder(Vector3::Zero, 0.5f, 2.0f, CFrame::Angles(0.0f, 0.0f, QUARTER_TURN)),
		Cylinder(Vector3{0.0f, 0.9f, 0.0f}, 0.5f, 2.0f, CFrame::Angles(QUARTER_TURN, 0.0f, 0.0f))
	);

	REQUIRE(solution.Touching);
	CheckNormal(solution.Normal, Vector3::YAxis);
	CHECK(solution.PointCount == 1);
	CHECK(solution.Penetrations[0] == Approx(0.1f).margin(1e-3));
}

TEST_CASE("a cylinder lying on a box rests on a line", "[physics][narrowphase]") {
	// The barrel against a face. Two points, for the same reason the parallel
	// pair needs two: one point lets it roll about the contact.
	const ContactSolution solution = BoxCylinder(
		Box(Vector3::Zero, Vector3{5.0f, 0.5f, 5.0f}),
		Cylinder(Vector3{0.0f, 0.95f, 0.0f}, 0.5f, 2.0f, CFrame::Angles(0.0f, 0.0f, QUARTER_TURN))
	);

	REQUIRE(solution.Touching);
	CheckNormal(solution.Normal, Vector3::YAxis);
	CHECK(solution.PointCount == 2);
	CHECK((solution.Positions[1] - solution.Positions[0]).Magnitude() == Approx(4.0f).margin(1e-3));
}

// --- the system ---------------------------------------------------------------

TEST_CASE("the narrow phase names its bodies the way the pair did", "[physics][narrowphase]") {
	// The end-to-end version of the convention case above. The sphere is
	// created first so it holds the smaller id and is therefore `A`, while the
	// pair function takes the box first because `ShapeKind::Box` sorts before
	// `Sphere` - so this only passes if the dispatcher flipped.
	Store store("narrowphase.convention");
	PreparePhysicsWorld(store, 1.0f);

	const Entity sphere =
		Place(store, Vector3::Zero, Shaped(ShapeKind::Sphere, Vector3{0.5f, 0.0f, 0.0f}), true);
	const Entity box =
		Place(store, Vector3{0.8f, 0.0f, 0.0f}, Shaped(ShapeKind::Box, Vector3{0.5f, 0.5f, 0.5f}), true);
	REQUIRE(sphere.Id < box.Id);

	Step(store);

	const auto manifolds = store.Resource<PhysicsWorld>()->Manifolds();
	REQUIRE(manifolds.size() == 1);
	CHECK(manifolds[0].A == sphere);
	CHECK(manifolds[0].B == box);

	// From A toward B, which is from the sphere toward the box: +X.
	CheckNormal(manifolds[0].Normal, Vector3::XAxis);
	// This analytic pair is cheaper to rebuild than to refresh and retain.
	PhysicsWorld &world = *store.ResourceMutable<PhysicsWorld>();
	CHECK(PipelineInternals::PersistentManifolds(world).empty());
	CHECK(PipelineInternals::PersistentCandidates(world).empty());
}

TEST_CASE("a candidate pair that does not really touch produces no manifold", "[physics][narrowphase]") {
	// The whole reason the step exists. Two spheres whose boxes overlap at the
	// corners and whose surfaces are nowhere near each other are a candidate
	// and not a contact.
	Store store("narrowphase.reject");
	PreparePhysicsWorld(store, 4.0f);

	Place(store, Vector3::Zero, Shaped(ShapeKind::Sphere, Vector3{0.5f, 0.0f, 0.0f}), true);
	Place(store, Vector3{0.9f, 0.9f, 0.0f}, Shaped(ShapeKind::Sphere, Vector3{0.5f, 0.0f, 0.0f}), true);

	Step(store);

	const PhysicsWorld &world = *store.Resource<PhysicsWorld>();
	CHECK(world.Pairs().size() == 1);
	CHECK(world.Manifolds().empty());
}

TEST_CASE("a trigger produces a manifold marked as one", "[physics][narrowphase]") {
	Store store("narrowphase.trigger");
	PreparePhysicsWorld(store, 1.0f);

	Place(store, Vector3::Zero, Shaped(ShapeKind::Box, Vector3{0.5f, 0.5f, 0.5f}, true), true);
	Place(store, Vector3{0.5f, 0.0f, 0.0f}, Shaped(ShapeKind::Box, Vector3{0.5f, 0.5f, 0.5f}), true);

	Step(store);

	const auto manifolds = store.Resource<PhysicsWorld>()->Manifolds();
	REQUIRE(manifolds.size() == 1);
	CHECK(manifolds[0].Trigger);
	CHECK(PipelineInternals::PersistentManifolds(*store.ResourceMutable<PhysicsWorld>()).empty());
}

TEST_CASE("persistent manifolds refresh local anchors under common motion", "[physics][narrowphase]") {
	Store store("narrowphase.persistent-refresh");
	PreparePhysicsWorld(store, 1.0f);

	const Collider box = Shaped(ShapeKind::Box, Vector3{0.5f, 0.5f, 0.5f});
	const Entity first = Place(store, Vector3::Zero, box, true);
	const Entity second = Place(store, Vector3{0.9f, 0.0f, 0.0f}, box, true);
	Step(store);

	PhysicsWorld &world = *store.ResourceMutable<PhysicsWorld>();
	REQUIRE(PipelineInternals::PersistentCandidates(world).size() == 1);
	CHECK(PersistentStats(world).Rebuilt == 0);
	const Vector3 admissionShift{0.02f, 0.01f, -0.01f};
	store.Set<Transform>(first, Transform{CFrame{admissionShift}});
	store.Set<Transform>(second, Transform{CFrame{Vector3{0.9f, 0.0f, 0.0f} + admissionShift}});
	Step(store);
	REQUIRE(PipelineInternals::PersistentManifolds(world).size() == 1);
	CHECK(PersistentStats(world).Rebuilt == 1);
	const ContactManifold before = world.Manifolds()[0];

	const Vector3 shift{0.01f, -0.02f, 0.015f};
	store.Set<Transform>(first, Transform{CFrame{admissionShift + shift}});
	store.Set<Transform>(second, Transform{CFrame{Vector3{0.9f, 0.0f, 0.0f} + admissionShift + shift}});
	Step(store);

	const auto stats = PersistentStats(world);
	CHECK(stats.Reused == 1);
	CHECK(stats.Rebuilt == 0);
	CHECK(stats.Rejected == 0);
	REQUIRE(world.Manifolds().size() == 1);
	const ContactManifold &after = world.Manifolds()[0];
	CHECK(after.PointCount == before.PointCount);
	for (size_t index = 0; index < after.PointCount; index++) {
		CHECK(after.Points[index].Feature == before.Points[index].Feature);
		CHECK(after.Points[index].Penetration == Approx(before.Points[index].Penetration).margin(1e-5));
		CHECK((after.Points[index].Position - before.Points[index].Position).FuzzyEq(shift, 1e-5f));
	}

	const Vector3 firstPosition = admissionShift + shift;
	const Vector3 secondPosition = Vector3{0.9f, 0.0f, 0.0f} + firstPosition + Vector3{-0.00005f, 0.0f, 0.0f};
	store.Set<Transform>(second, Transform{CFrame{secondPosition}});
	const ContactSolution exact = ContactBetween(
		Box(firstPosition, Vector3{0.5f, 0.5f, 0.5f}), Box(secondPosition, Vector3{0.5f, 0.5f, 0.5f})
	);
	Step(store);

	CHECK(PersistentStats(world).Reused == 1);
	REQUIRE(world.Manifolds().size() == 1);
	REQUIRE(world.Manifolds()[0].PointCount == exact.PointCount);
	for (size_t index = 0; index < exact.PointCount; index++) {
		CHECK(
			world.Manifolds()[0].Points[index].Penetration == Approx(exact.Penetrations[index]).margin(1e-5)
		);
	}
}

TEST_CASE("persistent manifolds reject drift before trusting old geometry", "[physics][narrowphase]") {
	Store store("narrowphase.persistent-reject");
	PreparePhysicsWorld(store, 2.0f);

	const Collider cylinder = Shaped(ShapeKind::Cylinder, Vector3{0.5f, 0.5f, 0.0f});
	Place(store, Vector3::Zero, cylinder, true);
	const Entity second = Place(store, Vector3{0.9f, 0.0f, 0.0f}, cylinder, true);
	Step(store);
	PhysicsWorld &world = *store.ResourceMutable<PhysicsWorld>();
	Step(store);
	REQUIRE(PipelineInternals::PersistentManifolds(world).size() == 1);

	store.Set<Transform>(second, Transform{CFrame{Vector3{0.9f, 0.0f, 0.9f}}});
	Step(store);

	const auto stats = PersistentStats(world);
	CHECK(stats.Reused == 0);
	CHECK(stats.Rejected == 1);
	CHECK(stats.Rebuilt == 0);
	CHECK(world.Pairs().size() == 1);
	CHECK(world.Manifolds().empty());
	CHECK(PipelineInternals::PersistentManifolds(world).empty());
}

TEST_CASE(
	"persistent manifold keys reject changed frames geometry and generations", "[physics][narrowphase]"
) {
	Store store("narrowphase.persistent-identity");
	PreparePhysicsWorld(store, 2.0f);

	const Collider box = Shaped(ShapeKind::Box, Vector3{0.5f, 0.5f, 0.5f});
	Place(store, Vector3::Zero, box, true);
	Entity second = Place(store, Vector3{0.9f, 0.0f, 0.0f}, box, true);
	Step(store);
	PhysicsWorld &world = *store.ResourceMutable<PhysicsWorld>();
	Step(store);
	REQUIRE(PipelineInternals::PersistentManifolds(world).size() == 1);

	store.Set<Transform>(
		second, Transform{CFrame{Vector3{0.9f, 0.0f, 0.0f}, CFrame::Angles(0.0f, 0.2f, 0.0f).Rotation()}}
	);
	Step(store);
	CHECK(PersistentStats(world).Rejected == 1);
	CHECK(PersistentStats(world).Rebuilt == 0);
	REQUIRE(world.Manifolds().size() == 1);
	CHECK(PipelineInternals::PersistentManifolds(world).empty());
	REQUIRE(PipelineInternals::PersistentCandidates(world).size() == 1);
	Step(store);
	CHECK(PersistentStats(world).Rebuilt == 1);
	REQUIRE(PipelineInternals::PersistentManifolds(world).size() == 1);

	store.Set<Collider>(second, Shaped(ShapeKind::Cylinder, Vector3{0.6f, 0.5f, 0.0f}));
	Step(store);
	CHECK(PersistentStats(world).Rejected == 1);
	CHECK(PersistentStats(world).Rebuilt == 0);
	REQUIRE(world.Manifolds().size() == 1);

	const uint64_t oldId = second.Id;
	store.Destroy(second);
	second = Place(store, Vector3{0.9f, 0.0f, 0.0f}, box, true);
	REQUIRE(second.Id != oldId);
	Step(store);
	CHECK(PersistentStats(world).Reused == 0);
	CHECK(PersistentStats(world).Rejected == 0);
	CHECK(PersistentStats(world).Rebuilt == 0);
	REQUIRE(world.Manifolds().size() == 1);
	CHECK(world.Manifolds()[0].B == second);
}

TEST_CASE("manifolds come out in pair order", "[physics][narrowphase]") {
	// Sequential impulse is order-dependent, so the solver's visit order is the
	// manifold list's order and the manifold list's order has to be the pair
	// list's. A step that filtered the pairs into a different sequence would
	// put two runs of one scene on different trajectories.
	Store store("narrowphase.order");
	PreparePhysicsWorld(store, 1.0f);

	for (int index = 0; index < 5; index++) {
		Place(
			store,
			Vector3{static_cast<float>(index) * 0.6f, 0.0f, 0.0f},
			Shaped(ShapeKind::Box, Vector3{0.5f, 0.5f, 0.5f}),
			true
		);
	}

	Step(store);

	const PhysicsWorld &world = *store.Resource<PhysicsWorld>();
	const auto manifolds = world.Manifolds();
	REQUIRE(manifolds.size() > 1);
	for (size_t index = 1; index < manifolds.size(); index++) {
		const bool ascending = manifolds[index - 1].A.Id < manifolds[index].A.Id ||
							   (manifolds[index - 1].A.Id == manifolds[index].A.Id &&
								manifolds[index - 1].B.Id < manifolds[index].B.Id);
		CHECK(ascending);
	}
	for (const ContactManifold &manifold : manifolds) {
		CHECK(manifold.A.Id < manifold.B.Id);
	}
}

TEST_CASE("manifolds remain ordered across fixed worker ranges", "[physics][narrowphase]") {
	// One more pair than a narrow-phase range. Each pair is isolated so this
	// checks the concatenation boundary rather than making a dense all-to-all
	// contact scene that hides it behind unrelated work.
	Store store("narrowphase.range-order");
	PreparePhysicsWorld(store, 1.0f);

	for (size_t index = 0; index <= NARROW_GRAIN; index++) {
		const float x = static_cast<float>(index) * 4.0f;
		Place(store, Vector3{x, 0.0f, 0.0f}, Shaped(ShapeKind::Box, Vector3{0.5f, 0.5f, 0.5f}), true);
		Place(store, Vector3{x + 0.6f, 0.0f, 0.0f}, Shaped(ShapeKind::Box, Vector3{0.5f, 0.5f, 0.5f}), true);
	}

	Step(store);

	const auto manifolds = store.Resource<PhysicsWorld>()->Manifolds();
	REQUIRE(manifolds.size() == NARROW_GRAIN + 1);
	for (size_t index = 1; index < manifolds.size(); index++) {
		const ContactManifold &previous = manifolds[index - 1];
		const ContactManifold &current = manifolds[index];
		CHECK(
			(previous.A.Id < current.A.Id || (previous.A.Id == current.A.Id && previous.B.Id < current.B.Id))
		);
	}
}

TEST_CASE("the manifold list is cleared and not freed", "[physics][narrowphase]") {
	Store store("narrowphase.capacity");
	PreparePhysicsWorld(store, 1.0f);

	for (int index = 0; index < 8; index++) {
		Place(
			store,
			Vector3{static_cast<float>(index) * 0.6f, 0.0f, 0.0f},
			Shaped(ShapeKind::Box, Vector3{0.5f, 0.5f, 0.5f}),
			true
		);
	}
	Step(store);
	Step(store);

	PhysicsWorld &world = *store.ResourceMutable<PhysicsWorld>();
	const size_t capacity = PipelineInternals::Manifolds(world).capacity();
	const size_t persistentCapacity = PipelineInternals::PersistentManifolds(world).capacity();
	const size_t persistentRetained = world.MemoryStats().Persistent.RetainedBytes;
	REQUIRE(capacity > 0);
	REQUIRE(persistentCapacity > 0);

	store.Each<Transform>([](Entity, Transform &transform) {
		transform.Frame.Position = transform.Frame.Position * 100.0f;
	});
	store.MarkAllChanged<Transform>();
	Step(store);

	CHECK(world.Manifolds().empty());
	CHECK(PipelineInternals::Manifolds(world).capacity() == capacity);
	CHECK(PipelineInternals::PersistentManifolds(world).empty());
	CHECK(PipelineInternals::PersistentManifolds(world).capacity() == persistentCapacity);
	CHECK(world.MemoryStats().Persistent.RetainedBytes >= persistentRetained);
}

TEST_CASE(
	"compacted narrow-phase outputs follow growing shrinking and empty ranges", "[physics][narrowphase]"
) {
	engine::physics::testing::JobPoolFixture jobPool;
	Store store("narrowphase.compact-lifecycle");
	PreparePhysicsWorld(store, 1.0f);
	const size_t pairCount = NARROW_GRAIN * engine::parallel::Jobs::MINIMUM_GRAINS + 1;
	std::vector<Entity> secondBodies;
	for (size_t index = 0; index < pairCount; index++) {
		const float x = static_cast<float>(index) * 4.0f;
		Place(store, Vector3{x, 0.0f, 0.0f}, Shaped(ShapeKind::Box, Vector3{0.5f, 0.5f, 0.5f}), true);
		secondBodies.push_back(Place(
			store, Vector3{x + 0.6f, 0.0f, 0.0f}, Shaped(ShapeKind::Box, Vector3{0.5f, 0.5f, 0.5f}), true
		));
	}
	for (const size_t touching : {pairCount, pairCount / 2, size_t{0}, pairCount}) {
		CAPTURE(touching);
		for (size_t index = 0; index < pairCount; index++) {
			store.GetMutable<Transform>(secondBodies[index])->Frame.Position.X =
				static_cast<float>(index) * 4.0f + (index < touching ? 0.6f : 1.6f);
		}
		// A step without workers follows one with them: it has one range for all pairs, and
		// must not bring back what the ranges of the step before it held.
		for (const bool serial : {false, true}) {
			CAPTURE(serial);
			engine::parallel::SetForceSerialCompute(serial);
			Step(store);
			engine::parallel::SetForceSerialCompute(false);
			const auto &world = *store.Resource<PhysicsWorld>();
			REQUIRE(world.Manifolds().size() == touching);
			for (size_t index = 1; index < world.Manifolds().size(); index++) {
				const auto &previous = world.Manifolds()[index - 1];
				const auto &current = world.Manifolds()[index];
				CHECK((
					previous.A.Id < current.A.Id || (previous.A == current.A && previous.B.Id < current.B.Id)
				));
			}
		}
	}
}

TEST_CASE("mixed compacted streams preserve keys and clear on source mismatch", "[physics][narrowphase]") {
	engine::physics::testing::JobPoolFixture jobPool;
	Store store("narrowphase.compact-mixed");
	PreparePhysicsWorld(store, 1.0f);
	store.AdvanceTick(1.0f / 60.0f);
	const size_t pairCount = NARROW_GRAIN * engine::parallel::Jobs::MINIMUM_GRAINS + 1;
	std::vector<engine::physics::CandidatePair> touching;
	std::vector<engine::physics::CandidatePair> speculative;
	for (size_t index = 0; index < pairCount; index++) {
		const bool separated = index % 2 != 0;
		const float x = static_cast<float>(index) * 4.0f;
		const Entity first =
			Place(store, Vector3{x, 0.0f, 0.0f}, Shaped(ShapeKind::Box, Vector3{0.5f, 0.5f, 0.5f}), true);
		const Entity second = Place(
			store,
			Vector3{x + (separated ? 1.001f : 0.6f), 0.0f, 0.0f},
			Shaped(ShapeKind::Box, Vector3{0.5f, 0.5f, 0.5f}),
			true
		);
		if (separated) store.GetMutable<engine::scene::Motion>(first)->Linear.X = 1.0f;
		(separated ? speculative : touching).push_back({first, second});
	}
	const auto checkKeys = [](const auto &actual, const auto &expected) {
		REQUIRE(actual.size() == expected.size());
		for (size_t index = 0; index < actual.size(); index++) {
			CHECK(actual[index].A == expected[index].A);
			CHECK(actual[index].B == expected[index].B);
		}
	};
	Step(store);
	auto &world = *store.ResourceMutable<PhysicsWorld>();
	checkKeys(world.Manifolds(), touching);
	checkKeys(PipelineInternals::SpeculativeManifolds(world), speculative);
	checkKeys(PipelineInternals::PersistentCandidates(world), touching);
	CHECK(PipelineInternals::PersistentManifolds(world).empty());
	Step(store);
	checkKeys(world.Manifolds(), touching);
	checkKeys(PipelineInternals::SpeculativeManifolds(world), speculative);
	checkKeys(PipelineInternals::PersistentManifolds(world), touching);
	CHECK(PipelineInternals::PersistentCandidates(world).empty());
	PipelineInternals::PairSources(world).pop_back();
	NarrowPhase(store);
	CHECK(world.Manifolds().empty());
	CHECK(PipelineInternals::SpeculativeManifolds(world).empty());
	CHECK(PipelineInternals::PersistentManifolds(world).empty());
	CHECK(PipelineInternals::PersistentCandidates(world).empty());
	CHECK(PipelineInternals::SolverManifoldOrder(world).empty());
	CHECK(PipelineInternals::ManifoldBatchOffsets(world).empty());
}
