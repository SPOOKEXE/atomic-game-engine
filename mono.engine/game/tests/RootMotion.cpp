#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/RootMotion.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/RootMotion.hpp>
#include <engine/scene/characters/Skinning.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <numbers>

TEST_SUITE_ID("engine.game.root-motion")
TEST_DEPENDS("engine.scene.animation")

using engine::core::Name;

namespace {
	using namespace engine;

	struct WalkingRig {
		ecs::Entity Model;
		ecs::Entity Rig;
		ecs::Entity Animator;
	};

	// A model holding a rig whose looped one-second clip walks joint 0 four
	// studs along -Z, playing at full track weight.
	WalkingRig MakeWalkingRig(ecs::Store &store, bool rootMotion, float weight) {
		scene::RegisterSceneClasses();
		WalkingRig made;
		made.Model = store.CreateInstance(scene::ModelClass(), "Walker");
		store.Set(made.Model, scene::Transform{});
		made.Rig = store.CreateInstance(ecs::Classes::Find(Name("MeshPart")), "Body");
		REQUIRE(store.SetParent(made.Rig, made.Model));
		store.Set(made.Rig, scene::Skeleton{Name("walk.rig"), 1, {}});
		const ecs::Entity bone = store.CreateInstance(scene::BoneClass(), "Root");
		REQUIRE(store.SetParent(bone, made.Rig));

		made.Animator = store.CreateInstance(scene::AnimatorClass(), "Animator");
		REQUIRE(store.SetParent(made.Animator, made.Rig));
		scene::Animator driver;
		driver.RootMotion = rootMotion;
		driver.RootMotionWeight = weight;
		store.Set(made.Animator, driver);

		const ecs::Entity clip = store.CreateInstance(ecs::Classes::Find(Name("Animation")), "Walk");
		store.Set(clip, scene::AnimationClip{Name("walk.clip"), Name("walk.rig")});
		const ecs::Entity track = store.CreateInstance(ecs::Classes::Find(Name("AnimationTrack")), "Track");
		REQUIRE(store.SetParent(track, made.Animator));
		scene::AnimationTrack playing;
		playing.Clip = clip;
		playing.Weight = 1;
		playing.FadeTime = 0;
		playing.Looped = true;
		playing.Playing = true;
		store.Set(track, playing);

		scene::RootMotionCurve curve;
		curve.Duration = 1;
		curve.Keys = {{0, {}}, {1, core::CFrame(core::Vector3{0, 0, -4})}};
		scene::RecordRootMotion(store, Name("walk.clip"), curve);
		return made;
	}

	// Runs the root motion and the track clock for 1.5 seconds, so the clip
	// wraps once on the way.
	void Walk(ecs::Store &store) {
		ecs::Scheduler scheduler;
		game::RegisterRootMotionSystem(scheduler);
		scene::RegisterAnimationClockSystem(scheduler);
		REQUIRE(scheduler.Validate().Status == ecs::SystemScheduleStatus::Ready);
		for (int tick = 0; tick < 90; tick++) {
			scheduler.Tick(store, 1.0f / 60.0f);
		}
	}
}

TEST_CASE("root motion moves a model by the clip's distance scaled by the weight", "[game][animation]") {
	using namespace engine;
	const auto walked = [](bool rootMotion, float weight) {
		ecs::Store store("root-motion.model");
		const WalkingRig rig = MakeWalkingRig(store, rootMotion, weight);
		// Turned a quarter about Y, so the clip's -Z is the world's -X.
		const core::CFrame turned =
			core::CFrame::FromAxisAngle(core::Vector3::YAxis, std::numbers::pi_v<float> / 2);
		store.GetMutable<scene::Transform>(rig.Model)->Frame = turned;
		store.GetMutable<scene::Transform>(rig.Rig)->Frame = turned;
		Walk(store);
		const core::CFrame model = store.Get<scene::Transform>(rig.Model)->Frame;
		CHECK(store.Get<scene::Transform>(rig.Rig)->Frame.Position.X == Catch::Approx(model.Position.X));
		CHECK(model.Position.Z == Catch::Approx(0).margin(1e-4));
		return model.Position.X;
	};

	CHECK(walked(true, 1.0f) == Catch::Approx(-6).margin(1e-3));
	CHECK(walked(true, 0.5f) == Catch::Approx(-3).margin(1e-3));
	CHECK(walked(false, 1.0f) == 0.0f);
	CHECK(walked(true, 0.0f) == 0.0f);
}

TEST_CASE("root motion drives a character through its humanoid", "[game][animation]") {
	using namespace engine;
	ecs::Store store("root-motion.character");
	const WalkingRig rig = MakeWalkingRig(store, true, 0.5f);
	const ecs::Entity body = store.CreateInstance(ecs::Classes::Find(Name("Part")), "HumanoidRootPart");
	REQUIRE(store.SetParent(body, rig.Model));
	store.Set(body, scene::Motion{});
	const ecs::Entity humanoid = store.CreateInstance(scene::HumanoidClass(), "Humanoid");
	REQUIRE(store.SetParent(humanoid, rig.Model));
	scene::Humanoid controls;
	controls.RootPart = body;
	controls.AutoRotate = false;
	store.Set(humanoid, controls);
	store.Set(rig.Model, scene::Character{body, humanoid});

	ecs::Scheduler scheduler;
	game::RegisterRootMotionSystem(scheduler);
	scheduler.Tick(store, 1.0f / 60.0f);

	// The model is left to the controller, which walks at half of 4 studs a second.
	CHECK(store.Get<scene::Transform>(rig.Model)->Frame.Position.Z == 0.0f);
	const scene::RootMotionDrives *drives = store.Resource<scene::RootMotionDrives>();
	REQUIRE(drives != nullptr);
	REQUIRE(drives->Bodies.contains(body));
	CHECK(drives->Bodies.at(body).Linear.Z == Catch::Approx(-2).margin(1e-3));
}

// The body moves as joint 0 is posed: a higher priority overrides the walk in
// proportion to its weight, and a track masked away from the root moves nothing.
TEST_CASE("root motion layers priorities and honours masks as the pose does", "[game][animation]") {
	using namespace engine;
	const auto walked = [](scene::AnimationPriority priority, bool masked) {
		ecs::Store store("root-motion.layers");
		const WalkingRig rig = MakeWalkingRig(store, true, 1.0f);
		const ecs::Entity arm = store.CreateInstance(scene::BoneClass(), "Arm");
		ecs::Entity rootBone = ecs::NULL_ENTITY;
		store.EachChild(rig.Rig, [&](ecs::Entity child) {
			if (store.Get<scene::Bone>(child) != nullptr) rootBone = child;
		});
		REQUIRE(store.SetParent(arm, rootBone));
		store.GetMutable<scene::Bone>(arm)->Joint = 1;

		// A second clip whose root walks four studs along +X per second.
		const ecs::Entity clip = store.CreateInstance(ecs::Classes::Find(Name("Animation")), "Strafe");
		store.Set(clip, scene::AnimationClip{Name("strafe.clip"), Name("walk.rig")});
		scene::RootMotionCurve curve;
		curve.Duration = 1;
		curve.Keys = {{0, {}}, {1, core::CFrame(core::Vector3{4, 0, 0})}};
		scene::RecordRootMotion(store, Name("strafe.clip"), curve);
		const ecs::Entity track = store.CreateInstance(ecs::Classes::Find(Name("AnimationTrack")), "Strafe");
		REQUIRE(store.SetParent(track, rig.Animator));
		scene::AnimationTrack playing;
		playing.Clip = clip;
		playing.Weight = 1;
		playing.FadeTime = 0;
		playing.Looped = true;
		playing.Playing = true;
		playing.Priority = priority;
		store.Set(track, playing);
		if (masked) {
			const std::array bones{Name("Arm")};
			REQUIRE(scene::SetAnimationTrackMask(store, track, bones, false));
		}
		Walk(store);
		return store.Get<scene::Transform>(rig.Model)->Frame.Position;
	};

	// Same priority: the two blend half and half.
	const core::Vector3 blended = walked(scene::AnimationPriority::Core, false);
	CHECK(blended.X == Catch::Approx(3).margin(1e-3));
	CHECK(blended.Z == Catch::Approx(-3).margin(1e-3));
	// Higher priority at full weight: the strafe alone.
	const core::Vector3 action = walked(scene::AnimationPriority::Action, false);
	CHECK(action.X == Catch::Approx(6).margin(1e-3));
	CHECK(action.Z == Catch::Approx(0).margin(1e-3));
	// Masked to the arm: the walk alone.
	const core::Vector3 masked = walked(scene::AnimationPriority::Action, true);
	CHECK(masked.X == Catch::Approx(0).margin(1e-3));
	CHECK(masked.Z == Catch::Approx(-6).margin(1e-3));
}

// A sync group follower travels at its leader's phase, not its own speed, so
// its root motion must follow the same step.
TEST_CASE("a sync group follower moves the body as far as its clip travels", "[game][animation]") {
	using namespace engine;
	ecs::Store store("root-motion.sync");
	const WalkingRig rig = MakeWalkingRig(store, true, 1.0f);
	scene::RecordClipTimeline(store, Name("walk.clip"), {1.0f, {}});

	// A two-second clip covering eight studs a cycle, which at the leader's
	// one cycle a second is eight studs a second whatever its own speed says.
	const ecs::Entity clip = store.CreateInstance(ecs::Classes::Find(Name("Animation")), "Run");
	store.Set(clip, scene::AnimationClip{Name("run.clip"), Name("walk.rig")});
	scene::RootMotionCurve curve;
	curve.Duration = 2;
	curve.Keys = {{0, {}}, {2, core::CFrame(core::Vector3{0, 0, -8})}};
	scene::RecordRootMotion(store, Name("run.clip"), curve);
	scene::RecordClipTimeline(store, Name("run.clip"), {2.0f, {}});
	const ecs::Entity run = store.CreateInstance(ecs::Classes::Find(Name("AnimationTrack")), "Run");
	REQUIRE(store.SetParent(run, rig.Animator));
	scene::AnimationTrack playing;
	playing.Clip = clip;
	playing.Weight = 0.5f;
	playing.WeightTarget = 0.5f;
	playing.FadeTime = 0;
	playing.Speed = 3;
	playing.Looped = true;
	playing.Playing = true;
	store.Set(run, playing);
	store.EachChild(rig.Animator, [&](ecs::Entity track) {
		REQUIRE(scene::SetAnimationTrackSyncGroup(store, track, Name("Locomotion")));
	});

	Walk(store);
	// (4 * 1 + 8 * 0.5) / 1.5 studs a second for 1.5 seconds.
	CHECK(store.Get<scene::Transform>(rig.Model)->Frame.Position.Z == Catch::Approx(-8).margin(1e-3));
}

// Root motion moves the rigs the pose samples: one in a ViewportFrame walks
// out of its spot, one kept in storage holds still.
TEST_CASE("root motion moves a rig in a ViewportFrame and not one in storage", "[game][animation]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	gui::RegisterGuiClasses();
	ecs::Store store("root-motion.viewport");
	scene::InstallServices(store);
	const ecs::Entity storage = scene::ServiceOf(store, ecs::Classes::Find(Name("ServerStorage")));
	const ecs::Entity viewport = store.CreateInstance(gui::GuiClass("ViewportFrame"), "Preview");
	REQUIRE(store.SetParent(viewport, storage));
	const WalkingRig shown = MakeWalkingRig(store, true, 1.0f);
	REQUIRE(store.SetParent(shown.Model, viewport));
	const WalkingRig stored = MakeWalkingRig(store, true, 1.0f);
	REQUIRE(store.SetParent(stored.Model, storage));
	scene::SyncWorldMembership(store);
	REQUIRE(store.Has<scene::OutsideWorld>(shown.Animator));
	REQUIRE_FALSE(store.Has<scene::Unpresented>(shown.Animator));
	REQUIRE(store.Has<scene::Unpresented>(stored.Animator));

	Walk(store);
	CHECK(store.Get<scene::Transform>(shown.Model)->Frame.Position.Z == Catch::Approx(-6).margin(1e-3));
	CHECK(store.Get<scene::Transform>(stored.Model)->Frame.Position.Z == 0.0f);
}
