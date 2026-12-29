// IK bone controllers over a three-bone arm: each solver brings the tip to a
// target in reach, a custom chain solves the same way, Weight 0 leaves the
// pose, and every solve records each bone before and after. A spring chain
// trails, settles and dual-quaternion skins a SkinMesh onto its bones; the
// SkinMesh's vertices only rig bones move land where the renderer skins the
// rig's own, also under an editor's animation preview. On its fixed clock it
// swings alike at 30 and 144 frames a second, is carried through a teleport,
// feels its root's motion only up to the speed limit, and stays out of a
// DeformCollider leg of its group. Through `scene.ik` it swings alike however
// many frames are drawn to a tick, and holds between two frames of no time.

#include "deform/ChainFrames.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/deform/BoneControllers.hpp>
#include <engine/scene/deform/DeformCollider.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

TEST_SUITE_ID("engine.scene.bonecontrollers")
TEST_DEPENDS("engine.core.math.kinematics")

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

		Vector3 Tip() {
			return scene::ResolveBone(Store, Bones[2]).Position;
		}
	};
}

TEST_CASE("every solver brings the tip to a target in reach", "[ik]") {
	for (const scene::IKSolver solver :
		 {scene::IKSolver::Fabrik, scene::IKSolver::TwoBone, scene::IKSolver::Ccd}) {
		Arm arm;
		const ecs::Entity controller = arm.Hierarchy(solver);
		REQUIRE(scene::BoneChainOf(arm.Store, controller).size() == 3);
		for (int i = 0; i < (solver == scene::IKSolver::Ccd ? 4 : 1); ++i)
			REQUIRE(scene::SolveBoneController(arm.Store, controller));
		CHECK(Distance(arm.Tip(), Vector3(1.2f, 1.2f, 0)) < 0.02f);
		CHECK(
			scene::BoneControllerError(arm.Store, controller).value() ==
			Approx(Distance(arm.Tip(), Vector3(1.2f, 1.2f, 0))).margin(1e-4)
		);
		// The bones keep their lengths.
		CHECK(
			Distance(
				scene::ResolveBone(arm.Store, arm.Bones[1]).Position,
				scene::ResolveBone(arm.Store, arm.Bones[0]).Position
			) == Approx(1).margin(1e-3)
		);
	}
}

// Out of reach, every solver stretches the arm straight at the target in one
// solve. A non-finite target solves nothing rather than writing NaN poses.
TEST_CASE("an unreachable target straightens the arm and a non-finite one is refused", "[ik]") {
	for (const scene::IKSolver solver :
		 {scene::IKSolver::Fabrik, scene::IKSolver::TwoBone, scene::IKSolver::Ccd}) {
		Arm arm;
		arm.Store.GetMutable<scene::Transform>(arm.Target)->Frame = CFrame(Vector3(10, 0, 0));
		const ecs::Entity controller = arm.Hierarchy(solver);
		REQUIRE(scene::SolveBoneController(arm.Store, controller));
		CHECK(Distance(arm.Tip(), Vector3(2, 0, 0)) < 0.02f);

		Arm broken;
		broken.Store.GetMutable<scene::Transform>(broken.Target)->Frame =
			CFrame(Vector3(std::nanf(""), 1, 0));
		CHECK_FALSE(scene::SolveBoneController(broken.Store, broken.Hierarchy(solver)));
		CHECK(Distance(broken.Tip(), Vector3(0, 2, 0)) < 1e-5f);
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

TEST_CASE("a destroyed controller leaves no solve behind once another solves", "[ik]") {
	Arm arm;
	const ecs::Entity gone = arm.Hierarchy(scene::IKSolver::Fabrik);
	REQUIRE(scene::SolveBoneController(arm.Store, gone));
	REQUIRE(scene::BoneControllerError(arm.Store, gone));
	arm.Store.Destroy(gone);

	const ecs::Entity kept = arm.Hierarchy(scene::IKSolver::Fabrik);
	REQUIRE(scene::SolveBoneController(arm.Store, kept));
	CHECK_FALSE(scene::BoneControllerError(arm.Store, gone));
	CHECK(scene::BoneInterpolations(arm.Store, gone).empty());
	CHECK(scene::BoneControllerError(arm.Store, kept));
	CHECK(scene::BoneInterpolations(arm.Store, kept).size() == 3);
}

TEST_CASE("a spring chain trails its moving root, keeps its lengths and settles", "[ik]") {
	Arm arm;
	const ecs::Entity spring = arm.Store.CreateInstance(scene::SpringBoneControllerClass());
	arm.Store.GetMutable<scene::IKHierarchyChain>(spring)->RootBone = arm.Bones[0];
	auto *row = arm.Store.GetMutable<scene::SpringBoneChain>(spring);
	row->Gravity = Vector3();
	row->Stiffness = 0.1f;
	scene::StepSpringBones(arm.Store, 1.0f / 60.0f);
	CHECK(Distance(arm.Tip(), Vector3(0, 2, 0)) < 1e-4f);
	// The rig jumps 1 along +X: the tip trails behind, the bones keep length.
	arm.Store.GetMutable<scene::Transform>(arm.Rig)->Frame = CFrame(Vector3(1, 0, 0));
	scene::StepSpringBones(arm.Store, 1.0f / 60.0f);
	CHECK(arm.Tip().X < 0.95f);
	CHECK(
		Distance(
			scene::ResolveBone(arm.Store, arm.Bones[2]).Position,
			scene::ResolveBone(arm.Store, arm.Bones[1]).Position
		) == Approx(1).margin(1e-3)
	);
	for (int i = 0; i < 400; ++i)
		scene::StepSpringBones(arm.Store, 1.0f / 60.0f);
	CHECK(Distance(arm.Tip(), Vector3(1, 2, 0)) < 0.02f);
}

// What is drawn lies between two steps of the spring clock. A body that whips
// round within a frame must not draw its bones across the arc, and so short.
TEST_CASE("a spring chain keeps its lengths on a body that spins, at uneven frame rates", "[ik]") {
	Arm arm;
	const ecs::Entity spring = arm.Store.CreateInstance(scene::SpringBoneControllerClass());
	arm.Store.GetMutable<scene::IKHierarchyChain>(spring)->RootBone = arm.Bones[0];
	auto *row = arm.Store.GetMutable<scene::SpringBoneChain>(spring);
	row->Gravity = Vector3();
	row->Stiffness = 0.3f;
	float longest = 0.0f, angle = 0.0f, farthest = 0.0f;
	for (int frame = 0; frame < 240; ++frame) {
		const float dt = frame % 7 == 0 ? 1.0f / 15.0f : frame % 2 == 0 ? 1.0f / 120.0f : 1.0f / 50.0f;
		// Half round in one frame now and then, and a fast spin between.
		angle += frame % 40 == 20 ? 3.1f : 9.0f * dt;
		arm.Store.GetMutable<scene::Transform>(arm.Rig)->Frame =
			CFrame::FromAxisAngle(Vector3(0, 0, 1), angle);
		scene::StepSpringBones(arm.Store, dt);
		for (size_t bone = 1; bone < 3; ++bone) {
			const float length = Distance(
				scene::ResolveBone(arm.Store, arm.Bones[bone]).Position,
				scene::ResolveBone(arm.Store, arm.Bones[bone - 1]).Position
			);
			longest = std::max(longest, std::abs(length - 1.0f));
		}
		farthest =
			std::max(farthest, Distance(arm.Tip(), Vector3(-2 * std::sin(angle), 2 * std::cos(angle), 0)));
	}
	CHECK(longest < 1e-3f);
	// It does swing: the tip is well off its animated place at times.
	CHECK(farthest > 0.3f);
}

TEST_CASE("a spring chain carried by its body never leaves its pose, however the body turns", "[ik]") {
	Arm arm;
	const ecs::Entity spring = arm.Store.CreateInstance(scene::SpringBoneControllerClass());
	arm.Store.GetMutable<scene::IKHierarchyChain>(spring)->RootBone = arm.Bones[0];
	arm.Store.GetMutable<scene::SpringBoneChain>(spring)->Gravity = Vector3();
	arm.Store.GetMutable<scene::SpringBoneChain>(spring)->Stiffness = 0.3f;
	scene::DeformInertia inertia;
	inertia.WorldInertia = 0.0f;
	arm.Store.Set(spring, inertia);
	float farthest = 0.0f, angle = 0.0f;
	for (int frame = 0; frame < 120; ++frame) {
		// Two substeps to a frame, so the pose between two frames counts.
		angle += frame % 20 == 10 ? 1.5f : 0.1f;
		arm.Store.GetMutable<scene::Transform>(arm.Rig)->Frame =
			CFrame::FromAxisAngle(Vector3(0, 0, 1), angle);
		scene::StepSpringBones(arm.Store, 1.0f / 60.0f);
		farthest =
			std::max(farthest, Distance(arm.Tip(), Vector3(-2 * std::sin(angle), 2 * std::cos(angle), 0)));
	}
	CHECK(farthest < 1e-3f);
}

TEST_CASE("an angle limit holds a spring chain near its animated direction", "[ik]") {
	Arm arm;
	const ecs::Entity spring = arm.Store.CreateInstance(scene::SpringBoneControllerClass());
	arm.Store.GetMutable<scene::IKHierarchyChain>(spring)->RootBone = arm.Bones[0];
	auto *row = arm.Store.GetMutable<scene::SpringBoneChain>(spring);
	row->Gravity = Vector3(-400, 0, 0);
	row->Stiffness = 0.0f;
	row->AngleLimit = 20.0f;
	for (int i = 0; i < 120; ++i)
		scene::StepSpringBones(arm.Store, 1.0f / 60.0f);
	// Gravity pulls hard along -X, but each bone turns at most 20 degrees.
	const Vector3 elbow = scene::ResolveBone(arm.Store, arm.Bones[1]).Position;
	const Vector3 tip = arm.Tip();
	const Vector3 d = (tip - elbow) / std::sqrt((tip - elbow).MagnitudeSquared());
	CHECK(std::acos(std::clamp(d.Y, -1.0f, 1.0f)) * 180.0f / 3.14159265f <= 20.5f);
	CHECK(tip.X < -0.2f);
}

namespace {
	// A thin column skinned to the arm: x = +-0.1 at y 0 (joint 0), y 1 (half
	// joint 0, half joint 1) and y 2 (joint 2), drawn by a MeshPart at the
	// rig's frame, with each bone's InverseBind its rest world frame inverted.
	struct SkinnedArm : Arm {
		ecs::Entity Mesh, Part, Spring;
		std::vector<Vector3> Rest{
			{-0.1f, 0, 0}, {0.1f, 0, 0}, {-0.1f, 1, 0}, {0.1f, 1, 0}, {-0.1f, 2, 0}, {0.1f, 2, 0}
		};

		SkinnedArm() {
			scene::RegisterSceneClasses();
			for (const ecs::Entity bone : Bones)
				Store.GetMutable<scene::Bone>(bone)->InverseBind = scene::ResolveBone(Store, bone).Inverse();
			Mesh = Store.CreateInstance(ecs::Classes::Find(core::Name("EditableMesh")));
			Weigh(
				{{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 1, 0, 0}, {0, 1, 0, 0}, {2, 0, 0, 0}, {2, 0, 0, 0}},
				{{1, 0, 0, 0},
				 {1, 0, 0, 0},
				 {0.5f, 0.5f, 0, 0},
				 {0.5f, 0.5f, 0, 0},
				 {1, 0, 0, 0},
				 {1, 0, 0, 0}}
			);
			Part = Store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")));
			Store.GetMutable<scene::Visual>(Part)->Mesh = scene::EditableMeshContentName(Store, Mesh);
			Store.GetMutable<scene::Bounds>(Part)->HalfExtent = Vector3(0.1f, 1, 0.5f);
			Spring = Store.CreateInstance(scene::SpringBoneControllerClass());
			Store.GetMutable<scene::IKHierarchyChain>(Spring)->RootBone = Bones[0];
			auto *row = Store.GetMutable<scene::SpringBoneChain>(Spring);
			row->Gravity = Vector3();
			row->Stiffness = 1.0f;
			row->SkinMesh = Part;
		}

		// Rebuilds the column with these joints and weights, before the first step.
		void Weigh(std::vector<scene::EditableJoints> joints, std::vector<scene::EditableWeights> weights) {
			scene::EditableMeshGeometry geometry;
			geometry.Positions = Rest;
			geometry.Normals.assign(6, Vector3(0, 0, 1));
			geometry.UVs.assign(6, core::Vector2());
			geometry.Colours.assign(6, core::Color3(1, 1, 1));
			geometry.Alphas.assign(6, 1.0f);
			geometry.Indices = {0, 1, 2, 1, 3, 2, 2, 3, 4, 3, 5, 4};
			geometry.Joints = std::move(joints);
			geometry.Weights = std::move(weights);
			REQUIRE(scene::ReplaceEditableMesh(Store, Mesh, geometry) == scene::EditableMeshCommit::Applied);
		}

		// Where the renderer draws rest vertex `v` with `joints` and `weights`
		// on this rig: `ApplySkin`'s linear blend over the skinning frames.
		Vector3
		RigSkinned(size_t v, const scene::EditableJoints &joints, const scene::EditableWeights &weights) {
			Vector3 sum;
			float total = 0.0f;
			for (size_t k = 0; k < 4; ++k) {
				total += weights[k];
				if (weights[k] <= 0.0f) continue;
				const auto *bone = Store.Get<scene::Bone>(Bones[joints[k]]);
				sum = sum + (scene::ResolveBone(Store, Bones[joints[k]]) * bone->InverseBind)
									.PointToWorldSpace(Rest[v]) *
								weights[k];
			}
			return sum / total;
		}

		const std::vector<Vector3> &Positions() {
			return Store.Get<scene::EditableMesh>(Mesh)->Positions;
		}
	};
}

TEST_CASE("a spring chain dual-quaternion skins its SkinMesh and keeps a bent joint's volume", "[ik]") {
	SkinnedArm arm;
	scene::StepSpringBones(arm.Store, 1.0f / 60.0f);
	for (size_t v = 0; v < arm.Rest.size(); ++v)
		CHECK(Distance(arm.Positions()[v], arm.Rest[v]) < 1e-4f);
	const auto *fit = arm.Store.Get<scene::EditableMeshFit>(arm.Mesh);
	REQUIRE(fit);
	CHECK(Distance(fit->Minimum, Vector3(-0.1f, 0, 0)) < 1e-6f);
	CHECK(Distance(fit->Maximum, Vector3(0.1f, 2, 0)) < 1e-6f);

	// Bone 1 turns 90 degrees about Z; Stiffness 1 keeps the animated pose.
	arm.Store.GetMutable<scene::Bone>(arm.Bones[1])->Transform =
		CFrame(Vector3(), glm::angleAxis(3.14159265f / 2.0f, glm::vec3(0, 0, 1)));
	scene::StepSpringBones(arm.Store, 1.0f / 60.0f);
	const auto *tip = arm.Store.Get<scene::Bone>(arm.Bones[2]);
	const Vector3 expected =
		(scene::ResolveBone(arm.Store, arm.Bones[2]) * tip->InverseBind).PointToWorldSpace(arm.Rest[5]);
	CHECK(Distance(arm.Positions()[5], expected) < 1e-4f);
	CHECK(Distance(arm.Positions()[5], Vector3(-1, 1.1f, 0)) < 1e-3f);
	// Half on the turned bone: the blend keeps its distance from the joint,
	// where a linear blend would pull it in to 0.1 * cos(45 degrees).
	const Vector3 joint = scene::ResolveBone(arm.Store, arm.Bones[1]).Position;
	for (size_t v : {size_t(2), size_t(3)})
		CHECK(Distance(arm.Positions()[v], joint) == Approx(0.1f).margin(1e-3));
}

TEST_CASE("clearing SkinMesh or destroying the controller writes the rest shape back", "[ik]") {
	for (const bool destroy : {false, true}) {
		SkinnedArm arm;
		arm.Store.GetMutable<scene::Bone>(arm.Bones[1])->Transform =
			CFrame(Vector3(), glm::angleAxis(1.0f, glm::vec3(0, 0, 1)));
		scene::StepSpringBones(arm.Store, 1.0f / 60.0f);
		REQUIRE(Distance(arm.Positions()[5], arm.Rest[5]) > 0.1f);
		if (destroy)
			arm.Store.DestroyInstance(arm.Spring);
		else
			arm.Store.GetMutable<scene::SpringBoneChain>(arm.Spring)->SkinMesh = ecs::NULL_ENTITY;
		scene::StepSpringBones(arm.Store, 1.0f / 60.0f);
		REQUIRE(arm.Positions().size() == arm.Rest.size());
		CHECK(std::memcmp(arm.Positions().data(), arm.Rest.data(), arm.Rest.size() * sizeof(Vector3)) == 0);
		CHECK(arm.Store.Get<scene::EditableMeshFit>(arm.Mesh) == nullptr);
	}
}

TEST_CASE("a SkinMesh vertex weighted to a bone outside the chain follows that bone", "[ik]") {
	SkinnedArm arm;
	// The chain starts at bone 1; bone 0 is the body bone it hangs from.
	arm.Store.GetMutable<scene::IKHierarchyChain>(arm.Spring)->RootBone = arm.Bones[1];
	arm.Store.GetMutable<scene::Bone>(arm.Bones[0])->Transform = CFrame(Vector3(0.5f, 0, 0));
	scene::StepSpringBones(arm.Store, 1.0f / 60.0f);
	// The seam vertices (weighted to bone 0) move with bone 0.
	CHECK(Distance(arm.Positions()[0], arm.Rest[0] + Vector3(0.5f, 0, 0)) < 1e-4f);
	CHECK(Distance(arm.Positions()[1], arm.Rest[1] + Vector3(0.5f, 0, 0)) < 1e-4f);
}

TEST_CASE("a SkinMesh vertex that only rig bones move is skinned as the renderer skins the rig", "[ik]") {
	SkinnedArm arm;
	// A fourth bone past the tip, so the chain is bones 2 and 3 and bones 0
	// and 1 are the body's.
	const ecs::Entity extra = arm.Store.CreateInstance(scene::BoneClass());
	arm.Store.SetParent(extra, arm.Bones[2]);
	arm.Store.GetMutable<scene::Bone>(extra)->Rest = CFrame(Vector3(0, 1, 0));
	arm.Store.GetMutable<scene::Bone>(extra)->Joint = 3;
	arm.Store.GetMutable<scene::Bone>(extra)->InverseBind = scene::ResolveBone(arm.Store, extra).Inverse();
	arm.Store.GetMutable<scene::Skeleton>(arm.Rig)->JointCount = 4;
	arm.Store.GetMutable<scene::IKHierarchyChain>(arm.Spring)->RootBone = arm.Bones[2];
	// A seam between the two body bones, the second vertex's weights short of
	// 1 as the renderer renormalizes them.
	const std::vector<scene::EditableJoints> joints{
		{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 1, 0, 0}, {0, 1, 0, 0}, {2, 0, 0, 0}, {2, 0, 0, 0}
	};
	const std::vector<scene::EditableWeights> weights{
		{1, 0, 0, 0}, {1, 0, 0, 0}, {0.5f, 0.5f, 0, 0}, {0.3f, 0.3f, 0, 0}, {1, 0, 0, 0}, {1, 0, 0, 0}
	};
	arm.Weigh(joints, weights);
	arm.Store.GetMutable<scene::Bone>(arm.Bones[1])->Transform =
		CFrame(Vector3(), glm::angleAxis(3.14159265f / 2.0f, glm::vec3(0, 0, 1)));
	scene::StepSpringBones(arm.Store, 1.0f / 60.0f);
	for (size_t v = 0; v < 4; ++v)
		CHECK(Distance(arm.Positions()[v], arm.RigSkinned(v, joints[v], weights[v])) < 1e-5f);
	// The linear blend pulls the seam in, where the chain's blend would not.
	const Vector3 joint = scene::ResolveBone(arm.Store, arm.Bones[1]).Position;
	CHECK(Distance(arm.Positions()[2], joint) == Approx(0.1f * std::cos(3.14159265f / 4.0f)).margin(1e-4));
}

TEST_CASE("a spring chain and its SkinMesh follow an editor's animation preview, not the rows", "[ik]") {
	SkinnedArm arm;
	REQUIRE(scene::BindSkeletonBones(arm.Store, arm.Rig, arm.Bones).empty());
	arm.Store.GetMutable<scene::IKHierarchyChain>(arm.Spring)->RootBone = arm.Bones[1];
	// As `EvaluateAnimations` previews a rig: every bone's pose in `Poses`,
	// the body bone and the chain's root turned, the rows left authored.
	scene::AnimationPreview preview;
	preview.Poses[arm.Bones[0]] = CFrame(Vector3(0.2f, 0, 0), glm::angleAxis(0.5f, glm::vec3(0, 0, 1)));
	preview.Poses[arm.Bones[1]] = CFrame(Vector3(), glm::angleAxis(-0.3f, glm::vec3(0, 0, 1)));
	preview.Poses[arm.Bones[2]] = CFrame();
	arm.Store.SetResource(preview);
	scene::StepSpringBones(arm.Store, 1.0f / 60.0f);
	for (const ecs::Entity bone : arm.Bones) {
		const CFrame &row = arm.Store.Get<scene::Bone>(bone)->Transform;
		CHECK(Distance(row.PointToWorldSpace(Vector3(1, 2, 3)), Vector3(1, 2, 3)) < 1e-6f);
	}
	// Where the renderer skins the previewed rig: one-bone vertices, the seam
	// on the body bone and the tip on the chain's last bone.
	scene::ResolveBones(arm.Store);
	const auto *posed = arm.Store.Resource<scene::AnimationPreview>();
	for (const auto &[v, bone] : {std::pair{0, 0}, {1, 0}, {4, 2}, {5, 2}}) {
		const CFrame skin =
			posed->WorldFrames.at(arm.Bones[bone]) * arm.Store.Get<scene::Bone>(arm.Bones[bone])->InverseBind;
		CHECK(Distance(arm.Positions()[v], skin.PointToWorldSpace(arm.Rest[v])) < 1e-4f);
	}
}

namespace {
	// A chain of `count` bones hanging down -Y from a rig part, one stud
	// apart, in a model under a root folder (as under Workspace), so a
	// DeformCollider in the model meets it.
	struct Hanging {
		ecs::Store Store{"spring"};
		ecs::Entity Model, Rig, Spring;
		std::vector<ecs::Entity> Bones;

		explicit Hanging(int count) {
			scene::RegisterSceneClasses();
			const ecs::Entity root = Store.CreateInstance(ecs::Classes::Find(core::Name("Folder")));
			Model = Store.CreateInstance(ecs::Classes::Find(core::Name("Model")));
			Store.SetParent(Model, root);
			Rig = Store.CreateInstance(scene::PartClass());
			Store.SetParent(Rig, Model);
			Store.Set<scene::Skeleton>(Rig, scene::Skeleton{core::Name("hanging"), uint16_t(count)});
			ecs::Entity parent = Rig;
			for (int i = 0; i < count; ++i) {
				const ecs::Entity bone = Store.CreateInstance(scene::BoneClass());
				Store.SetParent(bone, parent);
				Store.GetMutable<scene::Bone>(bone)->Rest = CFrame(Vector3(0, i == 0 ? 0.0f : -1.0f, 0));
				Store.GetMutable<scene::Bone>(bone)->Joint = uint16_t(i);
				Bones.push_back(bone);
				parent = bone;
			}
			Spring = Store.CreateInstance(scene::SpringBoneControllerClass());
			Store.SetParent(Spring, Model);
			Store.GetMutable<scene::IKHierarchyChain>(Spring)->RootBone = Bones[0];
		}

		scene::SpringBoneChain &Row() {
			return *Store.GetMutable<scene::SpringBoneChain>(Spring);
		}

		scene::DeformInertia &Inertia() {
			return *Store.GetMutable<scene::DeformInertia>(Spring);
		}

		void Place(const CFrame &frame) {
			Store.GetMutable<scene::Transform>(Rig)->Frame = frame;
		}

		std::vector<Vector3> Joints() {
			std::vector<Vector3> joints;
			for (const ecs::Entity bone : Bones)
				joints.push_back(scene::ResolveBone(Store, bone).Position);
			return joints;
		}

		// A vertical capsule DeformCollider of group "Legs" at `centre`,
		// under a part of the model.
		void Leg(const Vector3 &centre, float radius, float length) {
			const ecs::Entity holder = Store.CreateInstance(scene::PartClass());
			Store.SetParent(holder, Model);
			Store.GetMutable<scene::Transform>(holder)->Frame = CFrame(centre);
			const ecs::Entity leg = Store.CreateInstance(scene::DeformColliderClass());
			auto *row = Store.GetMutable<scene::DeformCollider>(leg);
			row->Shape = scene::DeformColliderShape::Capsule;
			row->Radius = radius;
			row->Length = length;
			row->Group = core::Name("Legs");
			Store.SetParent(leg, holder);
		}
	};

	// How far `point` is from the segment `a` to `b`.
	float FromSegment(const Vector3 &point, const Vector3 &a, const Vector3 &b) {
		const Vector3 d = b - a;
		const float t = std::clamp((point - a).Dot(d) / d.Dot(d), 0.0f, 1.0f);
		return Distance(point, a + d * t);
	}
}

TEST_CASE("a spring chain driven alike at 30 and 144 frames a second swings alike", "[ik]") {
	float swing = 0.0f;
	auto run = [&](int rate) {
		Hanging chain(5);
		chain.Row().Stiffness = 0.005f;
		chain.Row().Damping = 0.05f;
		for (int frame = 1; frame <= rate * 3; ++frame) {
			const double t = double(frame) / double(rate);
			chain.Place(CFrame(Vector3(
				float(1.5 * std::sin(2.0 * 3.14159265 * 0.7 * t)),
				0,
				float(0.8 * std::sin(2.0 * 3.14159265 * 0.45 * t))
			)));
			scene::StepSpringBones(chain.Store, 1.0f / float(rate));
			const std::vector<Vector3> joints = chain.Joints();
			swing = std::max(swing, Distance(joints[4], joints[0] + Vector3(0, -4, 0)));
		}
		return chain.Joints();
	};
	const std::vector<Vector3> slow = run(30), fast = run(144);
	// It swung, rather than hanging straight under the root.
	CHECK(swing > 0.5f);
	// Within 2% of the chain's length of each other at every joint.
	for (size_t i = 0; i < slow.size(); ++i)
		CHECK(Distance(slow[i], fast[i]) < 0.02f * 4.0f);
}

TEST_CASE("scene.ik swings a spring chain alike at 1 and at 8 frames to a tick", "[ik]") {
	constexpr int TICKS = 180;
	constexpr float TICK = 1.0f / 60.0f;
	float swing = 0.0f;
	const auto run = [&](int frames) {
		Hanging chain(5);
		chain.Row().Stiffness = 0.005f;
		chain.Row().Damping = 0.05f;
		// Carried half way with its root, which a frame that runs no substep
		// must not lose.
		chain.Inertia().WorldInertia = 0.5f;
		ecs::Scheduler scheduler;
		scene::RegisterBoneControllerSystem(scheduler);
		for (int tick = 0; tick < TICKS; ++tick) {
			chain.Store.AdvanceTick(TICK);
			for (int frame = 1; frame <= frames; ++frame) {
				const float alpha = float(frame) / float(frames);
				const double t = (double(tick) + double(alpha)) * double(TICK);
				chain.Store.SetFrame(TICK / float(frames), alpha);
				chain.Place(CFrame(Vector3(float(1.5 * std::sin(2.0 * 3.14159265 * 0.7 * t)), 0, 0)));
				scheduler.RunPhases(chain.Store, ecs::Phase::PreRender, ecs::Phase::PreRender);
			}
			const std::vector<Vector3> joints = chain.Joints();
			swing = std::max(swing, Distance(joints[4], joints[0] + Vector3(0, -4, 0)));
		}
		return chain.Joints();
	};
	const std::vector<Vector3> once = run(1), often = run(8);
	CHECK(swing > 0.15f);
	for (size_t i = 0; i < once.size(); ++i)
		CHECK(Distance(once[i], often[i]) < 0.02f * 4.0f);
}

TEST_CASE("a spring chain hangs as it did when no time has passed", "[ik]") {
	Hanging chain(4);
	chain.Row().Stiffness = 0.01f;
	for (int frame = 1; frame <= 20; ++frame) {
		chain.Place(CFrame(Vector3(float(std::sin(frame * 0.2)), 0, 0)));
		scene::StepSpringBones(chain.Store, 1.0f / 60.0f);
	}
	const std::vector<Vector3> hung = chain.Joints();
	REQUIRE(Distance(hung[3], hung[0] + Vector3(0, -3, 0)) > 0.1f);
	for (int frame = 0; frame < 3; ++frame) {
		// As the animation does on every frame between two ticks.
		for (const ecs::Entity bone : chain.Bones)
			chain.Store.GetMutable<scene::Bone>(bone)->Transform = CFrame();
		CHECK(scene::StepSpringBones(chain.Store, 0.0f) == 1);
		const std::vector<Vector3> now = chain.Joints();
		for (size_t i = 0; i < now.size(); ++i)
			CHECK(Distance(now[i], hung[i]) < 1e-5f);
	}
}

// The solvers read a chain once and turn it there. What they read has to be
// what `ResolveBone` finds in the store, to the last bit.
TEST_CASE("a chain read once gives every bone the frame the store resolves", "[ik]") {
	Hanging chain(6);
	chain.Place(CFrame(Vector3(3, 1, -2)) * CFrame::FromAxisAngle(Vector3(0, 1, 0), 0.7f));
	for (size_t i = 0; i < chain.Bones.size(); ++i)
		chain.Store.GetMutable<scene::Bone>(chain.Bones[i])->Transform =
			CFrame(Vector3(0.1f * float(i), 0, 0.05f)) *
			CFrame::FromAxisAngle(Vector3(1, 0, 0), 0.2f + 0.1f * float(i));
	// A bone apart from the rest, on no rig.
	const ecs::Entity loose = chain.Store.CreateInstance(scene::BoneClass());
	chain.Store.GetMutable<scene::Bone>(loose)->Rest = CFrame(Vector3(7, 8, 9));
	// Out of order, one named twice, and none of them the root.
	const std::vector<ecs::Entity> bones{
		chain.Bones[4], chain.Bones[2], loose, chain.Bones[5], chain.Bones[2]
	};
	scene::ChainFrames frames(chain.Store, bones, nullptr);
	const auto same = [&] {
		for (size_t i = 0; i < bones.size(); ++i) {
			const CFrame wanted = scene::ResolveBone(chain.Store, bones[i]), got = frames.World(i);
			INFO("bone " << i);
			CHECK(got.Position == wanted.Position);
			CHECK(got.Rotation() == wanted.Rotation());
		}
	};
	same();
	const CFrame turned = CFrame::FromAxisAngle(Vector3(0, 0, 1), 1.1f);
	frames.SetPose(1, turned);
	chain.Store.GetMutable<scene::Bone>(chain.Bones[2])->Transform = turned;
	same();
}

TEST_CASE("TeleportMode Keep carries a spring chain through a jump, Reset hangs it again", "[ik]") {
	const CFrame jump =
		CFrame(Vector3(50, 3, 20)) * CFrame(Vector3(), glm::angleAxis(1.2f, glm::vec3(0, 1, 0)));
	auto run = [&](bool teleport, scene::DeformTeleportMode mode) {
		Hanging chain(4);
		chain.Row().Gravity = Vector3();
		chain.Row().Stiffness = 0.01f;
		chain.Inertia().TeleportDistance = 10.0f;
		chain.Inertia().TeleportMode = mode;
		for (int frame = 1; frame <= 30; ++frame) {
			chain.Place(CFrame(Vector3(float(std::sin(frame * 0.2)), 0, 0)));
			scene::StepSpringBones(chain.Store, 1.0f / 60.0f);
		}
		if (teleport) chain.Place(jump * chain.Store.Get<scene::Transform>(chain.Rig)->Frame);
		scene::StepSpringBones(chain.Store, 1.0f / 60.0f);
		return chain.Joints();
	};
	const std::vector<Vector3> stayed = run(false, scene::DeformTeleportMode::Keep);
	const std::vector<Vector3> kept = run(true, scene::DeformTeleportMode::Keep);
	// Swinging when it jumped.
	CHECK(Distance(stayed[3], stayed[0] + Vector3(0, -3, 0)) > 0.1f);
	for (size_t i = 0; i < kept.size(); ++i)
		CHECK(Distance(kept[i], jump.PointToWorldSpace(stayed[i])) < 1e-4f);
	const std::vector<Vector3> reset = run(true, scene::DeformTeleportMode::Reset);
	for (size_t i = 1; i < reset.size(); ++i)
		CHECK(Distance(reset[i], reset[0] + jump.VectorToWorldSpace(Vector3(0, -float(i), 0))) < 1e-4f);
}

TEST_CASE("a spring chain feels its root's motion only up to WorldSpeedLimit", "[ik]") {
	// The rig runs along +X at 30 studs a second; without gravity, stiffness or
	// damping, the one free joint's speed relative to the rig is what the
	// chain felt, kept from then on as it circles the root.
	auto fastest = [](float limit) {
		Hanging chain(2);
		chain.Row().Gravity = Vector3();
		chain.Row().Stiffness = 0.0f;
		chain.Row().Damping = 0.0f;
		chain.Inertia().WorldSpeedLimit = limit;
		const float dt = 1.0f / 60.0f, speed = 30.0f;
		scene::StepSpringBones(chain.Store, dt);
		std::vector<Vector3> last = chain.Joints();
		float most = 0.0f;
		for (int frame = 1; frame <= 120; ++frame) {
			chain.Place(CFrame(Vector3(speed * dt * float(frame), 0, 0)));
			scene::StepSpringBones(chain.Store, dt);
			const std::vector<Vector3> now = chain.Joints();
			for (size_t i = 1; i < now.size(); ++i)
				most = std::max(most, Distance(now[i] - Vector3(speed * dt, 0, 0), last[i]) / dt);
			last = now;
		}
		return most;
	};
	CHECK(fastest(0.0f) > 20.0f);
	CHECK(fastest(2.0f) < 2.0f + 0.05f);
}

TEST_CASE("a spring chain's joints and bones stay out of a DeformCollider leg of its group", "[ik]") {
	// The rig sways left of a capsule leg; the chain swings into it.
	auto closest = [](bool collide) {
		Hanging chain(5);
		chain.Row().Stiffness = 0.01f;
		chain.Row().Damping = 0.02f;
		chain.Row().Radius = 0.1f;
		chain.Leg(Vector3(0.8f, -2.6f, 0), 0.3f, 3.0f);
		if (collide)
			chain.Store.GetMutable<scene::DeformColliderGroup>(chain.Spring)->Group = core::Name("Legs");
		const Vector3 bottom(0.8f, -4.1f, 0), top(0.8f, -1.1f, 0);
		float nearest = INFINITY;
		for (int frame = 1; frame <= 240; ++frame) {
			chain.Place(CFrame(Vector3(-0.6f + 0.9f * std::sin(frame * 3.0f / 60.0f), 0, 0)));
			scene::StepSpringBones(chain.Store, 1.0f / 60.0f);
			const std::vector<Vector3> joints = chain.Joints();
			for (size_t i = 1; i < joints.size(); ++i) {
				nearest = std::min(nearest, FromSegment(joints[i], bottom, top));
				// Each bone's midpoint too.
				nearest = std::min(nearest, FromSegment((joints[i] + joints[i - 1]) * 0.5f, bottom, top));
			}
		}
		return nearest;
	};
	CHECK(closest(false) < 0.3f);
	CHECK(closest(true) > 0.3f + 0.1f - 0.02f);
}
