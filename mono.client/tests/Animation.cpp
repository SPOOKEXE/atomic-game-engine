#include <engine/assets/Animation.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/presentation/Animation.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <client/Replicated.hpp>
#include <client/Scene.hpp>

TEST_SUITE_ID("client.animation")
TEST_DEPENDS("engine.scene.animation")
TEST_DEPENDS("engine.scene.skinning")
TEST_DEPENDS("engine.render.animation")
TEST_DEPENDS("engine.ecs.scheduler")

namespace {
	struct AnimationWorkers {
		AnimationWorkers() {
			engine::parallel::Jobs::Start(1);
		}
		~AnimationWorkers() {
			engine::parallel::Jobs::Stop();
		}
	};
}

TEST_CASE(
	"replica host samples received animation before publishing the skin palette",
	"[client][animation][replica]"
) {
	using namespace engine;
	AnimationWorkers workers;
	client::RegisterClientComponents();
	scene::RegisterSceneClasses();
	ecs::Store authority("animation.authority");
	scene::PartDesc description;
	description.Class = ecs::Classes::Find(core::Name("SkinnedMeshPart"));
	description.Frame = core::CFrame(core::Vector3{10, 1, 0});
	const auto rig = scene::MakePart(authority, description);
	REQUIRE(rig != ecs::NULL_ENTITY);
	authority.Set(rig, scene::Skeleton{core::Name("host.rig"), 1, {}});
	const auto bone = authority.CreateInstance(scene::BoneClass(), "Root");
	REQUIRE(authority.SetParent(bone, rig));
	scene::Bone joint;
	joint.Rest = core::CFrame(core::Vector3{0, 1, 0});
	authority.Set(bone, joint);
	const auto animator = authority.CreateInstance(scene::AnimatorClass(), "Animator");
	REQUIRE(authority.SetParent(animator, rig));
	const auto clip = authority.CreateInstance(ecs::Classes::Find(core::Name("Animation")), "Move");
	const auto buffer = authority.CreateInstance(ecs::Classes::Find(core::Name("AnimationBuffer")), "Clip");
	assets::AnimationData data;
	data.Duration = 1;
	data.Channels = {{0, {{0, {}}, {1, core::CFrame(core::Vector3{4, 0, 0})}}}};
	core::ByteWriter encoded;
	REQUIRE(assets::Animation::Write(encoded, data));
	REQUIRE(scene::SetAnimationBuffer(authority, buffer, encoded.Bytes()));
	authority.Set(clip, scene::AnimationClip{{}, core::Name("host.rig"), buffer});
	const auto track = authority.CreateInstance(ecs::Classes::Find(core::Name("AnimationTrack")), "Track");
	REQUIRE(authority.SetParent(track, animator));
	scene::AnimationTrack playing;
	playing.Clip = clip;
	playing.TimePosition = 0.5f;
	playing.Weight = 1;
	playing.WeightTarget = 1;
	playing.FadeTime = 0;
	playing.Playing = true;
	authority.Set(track, playing);
	core::ByteWriter snapshot;
	REQUIRE(authority.Save(snapshot));
	ecs::Store replica("animation.replica");
	core::ByteReader reader(snapshot.Bytes());
	REQUIRE(replica.Load(reader));
	replica.SetAdoptOnly(true);
	ecs::Scheduler scheduler;
	REQUIRE(client::BuildReplicatedWorld(replica, scheduler) != nullptr);
	REQUIRE(scheduler.HasSystem("evaluate-animations", ecs::Phase::PreRender));
	REQUIRE(scheduler.HasSystem("resolve-bones", ecs::Phase::PreRender));
	REQUIRE(scheduler.Validate().Status == ecs::SystemScheduleStatus::Ready);
	client::RecordReplicatedTick(replica, 1);
	for (int tick = 0; tick < 4; ++tick) {
		replica.AdvanceTick(0.125f);
		scheduler.RunPhases(replica, ecs::Phase::Input, ecs::Phase::Replication);
		replica.SetFrame(1.0f / 240.0f, 0);
		scheduler.RunPhases(replica, ecs::Phase::PreRender, ecs::Phase::PreRender);
	}
	CHECK(replica.Get<scene::AnimationTrack>(track)->TimePosition == 0.5f);
	CHECK(replica.Get<scene::AnimationTrack>(track)->Weight == 1);
	CHECK(replica.Get<scene::Bone>(bone)->Transform.Position.X == Catch::Approx(2));
	CHECK(replica.Get<scene::Bone>(bone)->WorldFrame.Position.X == Catch::Approx(12));
	CHECK(replica.Get<scene::Bone>(bone)->WorldFrame.Position.Y == Catch::Approx(2));
	const auto *draw = replica.Resource<render::DrawList>();
	REQUIRE(draw != nullptr);
	REQUIRE(draw->JointFrames.size() == 1);
	CHECK(draw->JointFrames[0].Position.X == Catch::Approx(2));
	CHECK(draw->JointFrames[0].Position.Y == Catch::Approx(1));

	render::RegisterAnimationPresentationSystems(scheduler);
	render::RegisterAnimationPresentationSystems(scheduler);
	REQUIRE(scheduler.Validate().Status == ecs::SystemScheduleStatus::Ready);
	scheduler.RunPhases(replica, ecs::Phase::PreRender, ecs::Phase::PreRender);
	CHECK(replica.Get<scene::AnimationTrack>(track)->TimePosition == 0.5f);
	CHECK(replica.Get<scene::Bone>(bone)->Transform.Position.X == Catch::Approx(2));
}

TEST_CASE("a joined world draws a skinned body where it draws its part", "[client][animation][replica]") {
	using namespace engine;
	AnimationWorkers workers;
	client::RegisterClientComponents();
	scene::RegisterSceneClasses();
	ecs::Store authority("skinned.authority");
	scene::PartDesc description;
	description.Class = ecs::Classes::Find(core::Name("SkinnedMeshPart"));
	const auto rig = scene::MakePart(authority, description);
	REQUIRE(rig != ecs::NULL_ENTITY);
	authority.Set(rig, scene::Skeleton{core::Name("host.rig"), 1, {}});
	const auto bone = authority.CreateInstance(scene::BoneClass(), "Root");
	REQUIRE(authority.SetParent(bone, rig));
	scene::Bone joint;
	joint.Rest = core::CFrame(core::Vector3{0, 1, 0});
	authority.Set(bone, joint);
	core::ByteWriter snapshot;
	REQUIRE(authority.Save(snapshot));
	ecs::Store replica("skinned.replica");
	core::ByteReader reader(snapshot.Bytes());
	REQUIRE(replica.Load(reader));
	replica.SetAdoptOnly(true);
	ecs::Scheduler scheduler;
	REQUIRE(client::BuildReplicatedWorld(replica, scheduler) != nullptr);

	// The part goes a metre a tick and is drawn some ticks behind what arrived.
	bool between = false;
	for (uint64_t tick = 1; tick <= 12; ++tick) {
		replica.GetMutable<scene::Transform>(rig)->Frame =
			core::CFrame(core::Vector3{static_cast<float>(tick), 0, 0});
		client::RecordReplicatedTick(replica, tick);
		replica.AdvanceTick(1.0f / 60.0f);
		for (int picture = 0; picture < 4; ++picture) {
			replica.SetFrame(1.0f / 240.0f, static_cast<float>(picture) / 4.0f);
			scheduler.RunPhases(replica, ecs::Phase::PreRender, ecs::Phase::PreRender);
			const auto *draw = replica.Resource<render::DrawList>();
			REQUIRE(draw != nullptr);
			REQUIRE(draw->Instances.size() == 1);
			REQUIRE(draw->JointFrames.size() == 1);
			const core::Vector3 part = draw->Instances[0].Frame.Position;
			const core::Vector3 worn = (draw->Instances[0].Frame * draw->JointFrames[0]).Position;
			INFO("tick " << tick << " picture " << picture << ": part " << part.X << ", body " << worn.X);
			CHECK((worn - part - core::Vector3{0, 1, 0}).Magnitude() < 1e-3f);
			between = between || part.X < static_cast<float>(tick) - 0.1f;
		}
	}
	CHECK(between);
}
