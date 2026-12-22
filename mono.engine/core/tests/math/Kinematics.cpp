// The kinematics solvers, called directly: each keeps bone lengths, reaches a
// target in reach, stretches toward one out of reach, and honours its pole or
// bend limit.

#include <engine/core/math/Kinematics.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cmath>

TEST_SUITE_ID("engine.core.math.kinematics")
TEST_TIER("fast")

namespace kin = engine::core::math::kinematics;
using Catch::Approx;
using engine::core::CFrame;
using engine::core::Vector3;

namespace {
	float Distance(const Vector3 &a, const Vector3 &b) {
		return std::sqrt((a - b).MagnitudeSquared());
	}

	// A straight chain up +Y, one unit per bone.
	std::vector<CFrame> Straight(size_t bones) {
		std::vector<CFrame> locals(bones, CFrame(Vector3(0, 1, 0)));
		locals[0] = CFrame();
		return locals;
	}
}

TEST_CASE("forward and to-local undo each other", "[kinematics]") {
	const CFrame base(Vector3(5, 0, 0), glm::angleAxis(0.3f, glm::vec3(0, 1, 0)));
	std::vector<CFrame> locals = Straight(4);
	locals[2] = CFrame(Vector3(0, 1, 0), glm::angleAxis(0.7f, glm::vec3(1, 0, 0)));
	const std::vector<CFrame> worlds = kin::Forward(base, locals);
	CHECK(worlds[1].Position.Y == Approx(1));
	const std::vector<CFrame> back = kin::ToLocal(base, worlds);
	for (size_t i = 0; i < locals.size(); ++i)
		CHECK(Distance(back[i].Position, locals[i].Position) < 1e-4f);
}

TEST_CASE("two-bone keeps lengths, reaches and bends toward the pole", "[kinematics]") {
	const Vector3 root(0, 0, 0), mid(0, -1, 0), tip(0, -2, 0);
	const auto reach = kin::TwoBone(root, mid, tip, Vector3(0, -1.2f, 0.8f), Vector3(0, 0, 5));
	CHECK(reach.Reached);
	CHECK(Distance(reach.Mid, root) == Approx(1).margin(1e-4));
	CHECK(Distance(reach.Tip, reach.Mid) == Approx(1).margin(1e-4));
	CHECK(Distance(reach.Tip, Vector3(0, -1.2f, 0.8f)) < 1e-4f);
	CHECK(reach.Mid.Z > 0.0f);
	const auto far = kin::TwoBone(root, mid, tip, Vector3(10, 0, 0), std::nullopt);
	CHECK_FALSE(far.Reached);
	CHECK(far.Tip.X == Approx(2).margin(1e-3));
	// A zero-length upper bone leaves one straight bone aimed at the target.
	const auto folded = kin::TwoBone(root, root, tip, Vector3(2, 0, 0), std::nullopt);
	CHECK(folded.Reached);
	CHECK(Distance(folded.Mid, root) < 1e-5f);
	CHECK(Distance(folded.Tip, Vector3(2, 0, 0)) < 1e-5f);
	const auto inside = kin::TwoBone(root, root, tip, Vector3(0, 0, 1), std::nullopt);
	CHECK_FALSE(inside.Reached);
	CHECK(Distance(inside.Tip, Vector3(0, 0, 2)) < 1e-5f);
}

TEST_CASE("FABRIK reaches a target in reach and keeps every segment", "[kinematics]") {
	std::vector<Vector3> joints;
	for (int i = 0; i < 5; ++i)
		joints.emplace_back(0.0f, float(i), 0.0f);
	kin::ChainOptions options;
	options.Iterations = 64;
	const Vector3 target(2, 2, 1);
	const kin::FabrikResult result = kin::Fabrik(joints, target, options);
	CHECK(result.Error <= options.Tolerance);
	CHECK(result.Joints[0].Y == 0.0f);
	for (size_t i = 0; i + 1 < result.Joints.size(); ++i)
		CHECK(Distance(result.Joints[i], result.Joints[i + 1]) == Approx(1).margin(1e-3));
}

TEST_CASE("a FABRIK bend limit holds every joint inside its cone", "[kinematics]") {
	std::vector<Vector3> joints;
	for (int i = 0; i < 4; ++i)
		joints.emplace_back(0.0f, float(i), 0.0f);
	kin::ChainOptions options;
	options.MaxBend = {-1, 0.2f, 0.2f};
	const kin::FabrikResult result = kin::Fabrik(joints, Vector3(0, 0.5f, 0), options);
	for (size_t i = 1; i + 1 < result.Joints.size(); ++i) {
		const Vector3 in = result.Joints[i] - result.Joints[i - 1],
					  out = result.Joints[i + 1] - result.Joints[i];
		CHECK(in.Angle(out) <= 0.2f + 1e-3f);
	}
}

TEST_CASE("CCD turns local rotations only and reaches the target", "[kinematics]") {
	const std::vector<CFrame> locals = Straight(4);
	kin::ChainOptions options;
	options.Iterations = 64;
	const Vector3 target(1.5f, 1.5f, 0);
	const kin::CcdResult result = kin::Ccd(CFrame(), locals, target, options);
	CHECK(result.Error < 1e-2f);
	for (size_t i = 0; i < locals.size(); ++i)
		CHECK(Distance(result.Locals[i].Position, locals[i].Position) < 1e-6f);
}

TEST_CASE("aim moves bones onto solved joints and points them along the chain", "[kinematics]") {
	const std::vector<CFrame> worlds = kin::Forward(CFrame(), Straight(3));
	const std::vector<Vector3> solved{Vector3(0, 0, 0), Vector3(1, 0, 0), Vector3(2, 0, 0)};
	const std::vector<CFrame> aimed = kin::Aim(worlds, solved);
	// Bone 0's up axis (its direction to the next joint) now points along +X.
	const Vector3 up = aimed[0].UpVector();
	CHECK(up.X == Approx(1).margin(1e-4));
	CHECK(aimed[2].Position.X == Approx(2));
}
