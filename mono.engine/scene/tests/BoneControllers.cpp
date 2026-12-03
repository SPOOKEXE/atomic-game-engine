// IK bone controllers over a three-bone arm: each solver brings the tip to a
// target in reach, a custom chain solves the same way, Weight 0 leaves the
// pose, and every solve records each bone before and after.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/characters/Skinning.hpp>
#include <engine/scene/deform/BoneControllers.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

TEST_SUITE_ID("engine.scene.bonecontrollers")
TEST_DEPENDS("engine.core.kinematics")

using namespace engine;
using Catch::Approx;
using core::CFrame;
using core::Vector3;

namespace {
	float Distance(const Vector3 &a, const Vector3 &b) {
		return std::sqrt((a - b).MagnitudeSquared());
	}

	// A rig part at the origin with root, elbow and tip bones one unit apart up
	// +Y, and a target part at (1.2, 1.2, 0).
	struct Arm {
		ecs::Store Store{"ik"};
		ecs::Entity Rig, Bones[3], Target;

		Arm() {
			scene::EnsureClassTree();
			Rig = Store.CreateInstance(scene::PartClass());
			Store.Set<scene::Skeleton>(Rig, scene::Skeleton{core::Name("arm"), 3});
			ecs::Entity parent = Rig;
			for (int i = 0; i < 3; ++i) {
				Bones[i] = Store.CreateInstance(scene::BoneClass());
				Store.SetParent(Bones[i], parent);
				auto *bone = Store.GetMutable<scene::Bone>(Bones[i]);
				bone->Rest = CFrame(Vector3(0, i == 0 ? 0.0f : 1.0f, 0));
				bone->Joint = uint16_t(i);
				parent = Bones[i];
			}
			Target = Store.CreateInstance(scene::PartClass());
			Store.GetMutable<scene::Transform>(Target)->Frame = CFrame(Vector3(1.2f, 1.2f, 0));
		}

		ecs::Entity Hierarchy(scene::IKSolver solver) {
			const ecs::Entity controller = Store.CreateInstance(scene::IKHierarchyBoneControllerClass());
			Store.GetMutable<scene::IKHierarchyChain>(controller)->RootBone = Bones[0];
			auto *settings = Store.GetMutable<scene::IKBoneController>(controller);
			settings->Target = Target;
			settings->Solver = solver;
			settings->Iterations = 64;
			return controller;
		}

		Vector3 Tip() { return scene::ResolveBone(Store, Bones[2]).Position; }
	};
}

TEST_CASE("every solver brings the tip to a target in reach", "[ik]") {
	for (const scene::IKSolver solver : {scene::IKSolver::Fabrik, scene::IKSolver::TwoBone, scene::IKSolver::Ccd}) {
		Arm arm;
		const ecs::Entity controller = arm.Hierarchy(solver);
		REQUIRE(scene::BoneChainOf(arm.Store, controller).size() == 3);
		for (int i = 0; i < (solver == scene::IKSolver::Ccd ? 4 : 1); ++i)
			REQUIRE(scene::SolveBoneController(arm.Store, controller));
		CHECK(Distance(arm.Tip(), Vector3(1.2f, 1.2f, 0)) < 0.02f);
		CHECK(scene::BoneControllerError(arm.Store, controller).value() == Approx(Distance(arm.Tip(), Vector3(1.2f, 1.2f, 0))).margin(1e-4));
		// The bones keep their lengths.
		CHECK(Distance(scene::ResolveBone(arm.Store, arm.Bones[1]).Position, scene::ResolveBone(arm.Store, arm.Bones[0]).Position) ==
			  Approx(1).margin(1e-3));
	}
}

TEST_CASE("a custom chain solves like the hierarchy it lists", "[ik]") {
	Arm arm;
	const ecs::Entity controller = arm.Store.CreateInstance(scene::IKCustomBoneControllerClass());
	arm.Store.GetMutable<scene::IKBoneController>(controller)->Target = arm.Target;
	CHECK_FALSE(scene::SolveBoneController(arm.Store, controller));
	REQUIRE(scene::SetBoneChain(arm.Store, controller, arm.Bones));
	CHECK_FALSE(scene::SetBoneChain(arm.Store, controller, std::array{arm.Target}));
	REQUIRE(scene::SolveBoneController(arm.Store, controller));
	CHECK(Distance(arm.Tip(), Vector3(1.2f, 1.2f, 0)) < 0.02f);
}

TEST_CASE("weight 0 leaves the pose and every solve records before and after", "[ik]") {
	Arm arm;
	const ecs::Entity controller = arm.Hierarchy(scene::IKSolver::Fabrik);
	arm.Store.GetMutable<scene::IKBoneController>(controller)->Weight = 0.0f;
	REQUIRE(scene::SolveBoneController(arm.Store, controller));
	CHECK(Distance(arm.Tip(), Vector3(0, 2, 0)) < 1e-5f);
	arm.Store.GetMutable<scene::IKBoneController>(controller)->Weight = 1.0f;
	REQUIRE(scene::SolveBoneController(arm.Store, controller));
	const auto record = scene::BoneInterpolations(arm.Store, controller);
	REQUIRE(record.size() == 3);
	CHECK(record[0].Bone == arm.Bones[0]);
	CHECK(record[0].Previous.Position == record[0].Current.Position);
	CHECK(scene::SolveBoneControllers(arm.Store) == 1);
}
