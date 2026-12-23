// Feet held where they land, over a rig whose pose never changes: the body is
// moved by hand and the ball of a planted foot must not follow it. The real
// clips and a real walk are measured in `client.motion-demo`.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/AnimatorSamples.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/deform/BoneControllers.hpp>
#include <engine/scene/deform/FootLock.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <vector>

TEST_SUITE_ID("engine.scene.footlock")
TEST_DEPENDS("engine.scene.bonecontrollers")

using namespace engine;
using Catch::Approx;
using core::CFrame;
using core::Name;
using core::Vector3;

namespace scene_foot_lock_test {
	constexpr float STEP = 1.0f / 60.0f;

	// Hips two metres up with two legs, knees a little bent.
	struct Legs {
		ecs::Store Store{"feet"};
		ecs::Entity Rig, Animator, Controller;
		std::array<ecs::Entity, 2> Feet;
		std::array<std::array<CFrame, 3>, 2> Rest;

		Legs() {
			scene::EnsureClassTree();
			Rig = Store.CreateInstance(scene::PartClass(), "Rig");
			Store.Set(Rig, scene::Skeleton{Name("legs"), 6, {}});
			for (size_t side = 0; side < 2; side++) {
				const std::string_view name = side == 0 ? "Left" : "Right";
				Rest[side] = {
					CFrame(Vector3{side == 0 ? -0.3f : 0.3f, 2.0f, 0.0f}) *
						CFrame::FromAxisAngle(Vector3::XAxis, 0.3f),
					CFrame(Vector3{0.0f, -0.95f, 0.0f}) * CFrame::FromAxisAngle(Vector3::XAxis, -0.6f),
					CFrame(Vector3{0.0f, -0.95f, 0.0f}) * CFrame::FromAxisAngle(Vector3::XAxis, 0.3f)
				};
				ecs::Entity parent = Rig;
				for (size_t joint = 0; joint < 3; joint++) {
					const ecs::Entity bone = Store.CreateInstance(
						scene::BoneClass(),
						std::string(name) + (joint == 0	  ? "UpperLeg"
											 : joint == 1 ? "LowerLeg"
														  : "Foot")
					);
					REQUIRE(Store.SetParent(bone, parent));
					scene::Bone row;
					row.Joint = static_cast<uint16_t>(side * 3 + joint);
					row.Rest = Rest[side][joint];
					Store.Set(bone, row);
					parent = bone;
				}
				Feet[side] = parent;
			}
			Animator = Store.CreateInstance(scene::AnimatorClass(), "Animator");
			REQUIRE(Store.SetParent(Animator, Rig));
			Controller = Store.CreateInstance(ecs::Classes::Find(Name("FootLockController")), "Feet");
			REQUIRE(Store.SetParent(Controller, Rig));
			Store.GetMutable<scene::FootLockController>(Controller)->StrideWarp = 0.0f;
		}

		// The animator's work for a frame: the pose again and which feet it plants.
		void Pose(bool left, bool right) {
			Store.EachDescendant(Rig, [&](ecs::Entity bone) {
				if (Store.Get<scene::Bone>(bone) != nullptr)
					Store.GetMutable<scene::Bone>(bone)->Transform = {};
			});
			scene::AnimatorSamples samples;
			samples.Animators[Animator].Curves = {
				{Name("LeftFootContact"), left ? 1.0f : 0.0f, 1.0f, left ? 1.0f : 0.0f},
				{Name("RightFootContact"), right ? 1.0f : 0.0f, 1.0f, right ? 1.0f : 0.0f}
			};
			Store.SetResource(samples);
		}

		// One frame with the body moved by `by`.
		void Frame(const Vector3 &by, bool left, bool right) {
			Store.AdvanceTick(STEP);
			CFrame &frame = Store.GetMutable<scene::Transform>(Rig)->Frame;
			frame.Position = frame.Position + by;
			Pose(left, right);
			CHECK(scene::SolveFootLocks(Store) == 1);
		}

		Vector3 Ball(size_t side) const {
			return scene::ResolveBone(Store, Feet[side])
				.PointToWorldSpace(scene::FootLockController{}.BallOffset);
		}
	};
}

TEST_CASE("a planted foot stays where it landed until the leg cannot reach", "[ik][animation]") {
	using namespace scene_foot_lock_test;
	Legs legs;
	legs.Frame({}, true, false);
	const Vector3 planted = legs.Ball(0);
	const Vector3 stride{0.0f, 0.0f, -0.02f};

	// Half a metre on, the held ball is where it was and the free one came along.
	const Vector3 free = legs.Ball(1);
	for (int frame = 0; frame < 25; frame++) {
		legs.Frame(stride, true, false);
		INFO("frame " << frame);
		CHECK((legs.Ball(0) - planted).Magnitude() < 2e-3f);
	}
	CHECK((legs.Ball(1) - free).Z == Approx(-0.5f).margin(1e-3));
	// Asked twice in a frame it answers the same.
	const Vector3 once = legs.Ball(0);
	legs.Pose(true, false);
	(void)scene::SolveFootLocks(legs.Store);
	CHECK((legs.Ball(0) - once).Magnitude() < 1e-4f);
	const scene::FootLockState *state = scene::FootLockStateOf(legs.Store, legs.Controller);
	REQUIRE(state != nullptr);
	CHECK(state->Feet[0].Held);
	CHECK_FALSE(state->Feet[1].Held);

	// Past the release distance it lets go, and catches up over its blend time
	// rather than in a frame.
	Vector3 last = legs.Ball(0);
	float farthest = 0.0f, highest = 0.0f;
	bool released = false;
	for (int frame = 0; frame < 20; frame++) {
		legs.Frame(stride, true, false);
		farthest = std::max(farthest, (legs.Ball(0) - last).Magnitude());
		last = legs.Ball(0);
		highest = std::max(highest, last.Y - planted.Y);
		released = released || !scene::FootLockStateOf(legs.Store, legs.Controller)->Feet[0].Held;
	}
	CHECK(released);
	CHECK(farthest < 0.3f);
	// It steps there, and does not skate.
	CHECK(highest > 0.12f);

	// Lifted, it comes back to the clip exactly.
	for (int frame = 0; frame < 10; frame++)
		legs.Frame(stride, false, false);
	const Vector3 lifted = legs.Ball(0);
	legs.Pose(false, false);
	CHECK((lifted - legs.Ball(0)).Magnitude() < 1e-4f);

	// The world's origin moving is not the body moving.
	legs.Frame({}, true, true);
	const Vector3 held = legs.Ball(0);
	const Vector3 origin{1000.0f, 0.0f, -500.0f};
	scene::MoveFootLocks(legs.Store, origin);
	legs.Frame(origin, true, true);
	CHECK((legs.Ball(0) - held - origin).Magnitude() < 5e-3f);

	// Switched off it leaves the pose alone.
	legs.Store.GetMutable<scene::FootLockController>(legs.Controller)->Enabled = false;
	legs.Store.AdvanceTick(STEP);
	legs.Pose(true, true);
	const Vector3 posed = legs.Ball(0);
	CHECK(scene::SolveFootLocks(legs.Store) == 0);
	CHECK((legs.Ball(0) - posed).Magnitude() == 0.0f);
}

TEST_CASE("a foot is not held in the air or drawn through the floor", "[ik][animation]") {
	using namespace scene_foot_lock_test;
	Legs legs;
	// Turns the left hip, knee and ankle from their rest.
	const auto bend = [&](std::array<float, 3> by) {
		legs.Store.AdvanceTick(STEP);
		legs.Pose(true, true);
		ecs::Entity bone = legs.Feet[0];
		for (size_t joint = 3; joint-- > 0; bone = legs.Store.ParentOf(bone))
			legs.Store.GetMutable<scene::Bone>(bone)->Transform =
				CFrame::FromAxisAngle(Vector3::XAxis, by[joint]);
	};
	const auto held = [&] { return scene::FootLockStateOf(legs.Store, legs.Controller)->Feet[0].Held; };
	legs.Pose(true, true);
	const float floor = legs.Ball(0).Y;

	// The curve calls it planted, but a transition still has the knee bent.
	bend({0.0f, -0.9f, 0.0f});
	REQUIRE(legs.Ball(0).Y > floor + 0.2f);
	(void)scene::SolveFootLocks(legs.Store);
	CHECK_FALSE(held());
	CHECK(scene::FootLockStateOf(legs.Store, legs.Controller)->Feet[1].Held);
	bend({0.0f, 0.0f, 0.0f});
	(void)scene::SolveFootLocks(legs.Store);
	CHECK(held());

	// A straight leg would put the ball under the floor the rest pose stands on.
	legs.Store.GetMutable<scene::FootLockController>(legs.Controller)->LockFeet = false;
	bend({-0.3f, 0.6f, -0.3f});
	REQUIRE(legs.Ball(0).Y < floor - 0.05f);
	for (int frame = 0; frame < 20; frame++) {
		bend({-0.3f, 0.6f, -0.3f});
		(void)scene::SolveFootLocks(legs.Store);
	}
	CHECK(legs.Ball(0).Y == Approx(floor).margin(2e-3));
}

TEST_CASE("a rig a character wears is solved where the body is now", "[ik][animation]") {
	using namespace scene_foot_lock_test;
	Legs legs;
	const ecs::Entity root = legs.Store.CreateInstance(scene::PartClass(), "HumanoidRootPart");
	scene::CharacterLimb limb;
	limb.Root = root;
	legs.Store.Set(legs.Rig, limb);
	ecs::Scheduler systems;
	scene::RegisterBoneControllerSystem(systems);
	// The rig's own frame is written after the feet are solved, as
	// `character.pose` does it.
	const auto frame = [&](float speed) {
		legs.Store.AdvanceTick(STEP);
		legs.Store.GetMutable<scene::Transform>(root)->Frame.Position.Z -= speed * STEP;
		legs.Pose(true, false);
		systems.RunPhases(legs.Store, ecs::Phase::PreRender, ecs::Phase::PreRender);
		legs.Store.GetMutable<scene::Transform>(legs.Rig)->Frame =
			legs.Store.Get<scene::Transform>(root)->Frame;
		return legs.Ball(0);
	};
	const Vector3 planted = frame(0.0f);
	// The speed changes in one tick, which a solve a frame behind shows as a skid.
	for (const float speed : {0.0f, 6.0f, 6.0f, 0.0f, 0.0f, 3.0f})
		CHECK((frame(speed) - planted).Magnitude() < 2e-3f);
}

TEST_CASE("a stride is stretched to the speed the body has", "[ik][animation]") {
	using namespace scene_foot_lock_test;
	const auto reach = [](float speed) {
		Legs legs;
		// The left foot half a metre ahead of its hip, in a clip that walks at
		// two metres a second.
		legs.Store.GetMutable<scene::FootLockController>(legs.Controller)->StrideWarp = 1.0f;
		const auto lean = [&] {
			legs.Pose(false, false);
			legs.Store.ResourceMutable<scene::AnimatorSamples>()->Animators[legs.Animator].RootVelocity =
				Vector3{0.0f, 0.0f, -2.0f};
			const ecs::Entity hip = legs.Store.ParentOf(legs.Store.ParentOf(legs.Feet[0]));
			legs.Store.GetMutable<scene::Bone>(hip)->Transform = CFrame::FromAxisAngle(Vector3::XAxis, 0.25f);
		};
		for (int frame = 0; frame < 60; frame++) {
			legs.Store.AdvanceTick(STEP);
			legs.Store.GetMutable<scene::Transform>(legs.Rig)->Frame.Position.Z -= speed * STEP;
			lean();
			(void)scene::SolveFootLocks(legs.Store);
		}
		const float hip = legs.Store.Get<scene::Transform>(legs.Rig)->Frame.Position.Z;
		return legs.Ball(0).Z - hip;
	};
	const float same = reach(2.0f), faster = reach(2.6f), slower = reach(1.4f);
	CHECK(std::abs(same) > 0.3f);
	CHECK(faster == Approx(same * 1.3f).epsilon(0.02));
	CHECK(slower == Approx(same * 0.7f).epsilon(0.02));
}
