#include <engine/assets/Animation.hpp>
#include <engine/assets/CompressedAnimation.hpp>
#include <engine/assets/Mesh.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/render/presentation/Animation.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/UpdateCadence.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/AnimatorSamples.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/scene/portals/PortalTransfer.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.animation")
TEST_DEPENDS("engine.scene.animation")
TEST_DEPENDS("engine.scene.update-cadence")

using engine::core::Name;

namespace {
	struct CadencedRig {
		engine::ecs::Entity Rig;
		engine::ecs::Entity Bone;
		engine::ecs::Entity Animator;
		engine::ecs::Entity Track;
		engine::ecs::Entity Clip;
	};

	CadencedRig MakeCadencedRig(engine::ecs::Store &store) {
		using namespace engine;
		CadencedRig made;
		made.Rig = store.CreateInstance(ecs::Classes::Find(Name("MeshPart")), "CadencedRig");
		store.Set(made.Rig, scene::Skeleton{Name("cadence.rig"), 1, {}});
		made.Bone = store.CreateInstance(scene::BoneClass(), "Root");
		REQUIRE(store.SetParent(made.Bone, made.Rig));
		made.Animator = store.CreateInstance(scene::AnimatorClass(), "Animator");
		REQUIRE(store.SetParent(made.Animator, made.Rig));
		made.Clip = store.CreateInstance(ecs::Classes::Find(Name("Animation")), "Move");
		store.Set(made.Clip, scene::AnimationClip{Name("cadence.move"), Name("cadence.rig")});
		made.Track = store.CreateInstance(ecs::Classes::Find(Name("AnimationTrack")), "Track");
		REQUIRE(store.SetParent(made.Track, made.Animator));
		scene::AnimationTrack playing;
		playing.Clip = made.Clip;
		playing.Weight = 1;
		playing.FadeTime = 0;
		playing.Playing = true;
		store.Set(made.Track, playing);
		assets::AnimationData clip;
		clip.Duration = 32;
		clip.Channels = {{0, {{0, {}}, {32, core::CFrame(core::Vector3{128, 0, 0})}}}};
		REQUIRE(render::RecordAnimation(store, Name("cadence.move"), clip));
		return made;
	}

	engine::scene::UpdateCadence PosePolicy() {
		engine::scene::UpdateCadence policy;
		policy.Identity = Name("town.citizen.baker");
		policy.Domains[static_cast<size_t>(engine::scene::UpdateDomain::VisualPose)] = {4, 8};
		policy.DemotionDelayTicks = 2;
		return policy;
	}
}

TEST_CASE("animation evaluation keeps track lists separate between animators", "[render][animation]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("animation.independent-tracks");
	const auto first = MakeCadencedRig(store);
	const auto second = MakeCadencedRig(store);
	store.GetMutable<scene::AnimationTrack>(first.Track)->TimePosition = 1;
	store.GetMutable<scene::AnimationTrack>(second.Track)->TimePosition = 2;
	REQUIRE(render::EvaluateAnimations(store) == 2);
	CHECK(store.Get<scene::Bone>(first.Bone)->Transform.Position.X == 4);
	CHECK(store.Get<scene::Bone>(second.Bone)->Transform.Position.X == 8);
	store.GetMutable<scene::AnimationTrack>(first.Track)->Playing = false;
	store.GetMutable<scene::AnimationTrack>(second.Track)->TimePosition = 3;
	REQUIRE(render::EvaluateAnimations(store) == 2);
	CHECK(store.Get<scene::Bone>(first.Bone)->Transform.Position.X == 0);
	CHECK(store.Get<scene::Bone>(second.Bone)->Transform.Position.X == 12);
	// A priority no enum names, which a server can put in a row, is the top layer.
	store.GetMutable<scene::AnimationTrack>(second.Track)->Priority =
		static_cast<scene::AnimationPriority>(255);
	store.GetMutable<scene::AnimationTrack>(second.Track)->TimePosition = 4;
	REQUIRE(render::EvaluateAnimations(store) == 1);
	CHECK(store.Get<scene::Bone>(second.Bone)->Transform.Position.X == 16);
}

// The row is public, so whoever writes it without its reader can leave any byte there.
TEST_CASE("a track on a layer that does not exist plays on the highest one", "[render][animation]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("animation.unknown-layer");
	const auto rig = MakeCadencedRig(store);
	auto *track = store.GetMutable<scene::AnimationTrack>(rig.Track);
	track->TimePosition = 1;
	track->Priority = static_cast<scene::AnimationPriority>(200);
	REQUIRE(render::EvaluateAnimations(store) == 1);
	CHECK(store.Get<scene::Bone>(rig.Bone)->Transform.Position.X == 4);
}

// Who sits under an animator and its rig is kept between frames, and a
// reparent is seen on the next frame.
TEST_CASE("animation evaluation follows a track and a bone moved between animators", "[render][animation]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("animation.moved-members");
	const auto first = MakeCadencedRig(store);
	const auto second = MakeCadencedRig(store);
	store.GetMutable<scene::AnimationTrack>(first.Track)->TimePosition = 1;
	store.GetMutable<scene::AnimationTrack>(second.Track)->TimePosition = 3;
	REQUIRE(render::EvaluateAnimations(store) == 2);
	const auto *catalogue = store.Resource<render::AnimationCatalogue>();
	REQUIRE(catalogue != nullptr);
	CHECK(catalogue->Members.size() == 2);
	const uint64_t layout = catalogue->MembersLayout;
	const uint64_t parents = catalogue->MembersParents;

	// A frame that moves nothing keeps what the first one gathered.
	store.GetMutable<scene::AnimationTrack>(first.Track)->TimePosition = 2;
	REQUIRE(render::EvaluateAnimations(store) == 1);
	CHECK(store.Get<scene::Bone>(first.Bone)->Transform.Position.X == 8);
	CHECK(catalogue->MembersLayout == layout);
	CHECK(catalogue->MembersParents == parents);

	// The second track now plays on the first rig, and the second rig has
	// nothing left playing.
	store.GetMutable<scene::AnimationTrack>(first.Track)->Playing = false;
	REQUIRE(store.SetParent(second.Track, first.Animator));
	render::EvaluateAnimations(store);
	CHECK(store.Get<scene::Bone>(first.Bone)->Transform.Position.X == 12);
	CHECK(store.Get<scene::Bone>(second.Bone)->Transform.Position.X == 0);

	// The second bone now hangs under the first rig and takes its pose.
	REQUIRE(store.SetParent(second.Bone, first.Rig));
	store.GetMutable<scene::AnimationTrack>(second.Track)->TimePosition = 4;
	render::EvaluateAnimations(store);
	CHECK(store.Get<scene::Bone>(first.Bone)->Transform.Position.X == 16);
	CHECK(store.Get<scene::Bone>(second.Bone)->Transform.Position.X == 16);
}

// Between two ticks nothing an animator reads moves, and it is given the pose
// it had. Anything it does read has to be noticed.
TEST_CASE(
	"a kept pose is what the clips give, until something it was made of changes", "[render][animation]"
) {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("animation.kept");
	const auto rig = MakeCadencedRig(store);
	const auto x = [&] { return store.Get<scene::Bone>(rig.Bone)->Transform.Position.X; };
	const auto evaluated = [&](float wanted) {
		(void)render::EvaluateAnimations(store);
		CHECK(x() == Catch::Approx(wanted).margin(1e-4));
		// Whatever solves over the animation is written over on the next frame.
		store.GetMutable<scene::Bone>(rig.Bone)->Transform = core::CFrame(core::Vector3{-9, -9, -9});
		CHECK(render::EvaluateAnimations(store) == 1);
		CHECK(x() == Catch::Approx(wanted).margin(1e-4));
		CHECK(render::EvaluateAnimations(store) == 0);
	};
	const auto kept = [&]() -> auto & { return store.ResourceMutable<render::AnimationCatalogue>()->Kept; };
	const auto track = [&] { return store.GetMutable<scene::AnimationTrack>(rig.Track); };

	track()->TimePosition = 1;
	evaluated(4);
	// The kept pose is really the one given, not a second reading of the clip.
	REQUIRE(kept().at(rig.Animator).Posed.size() == 1);
	kept().at(rig.Animator).Posed[0] = core::CFrame(core::Vector3{77, 0, 0});
	(void)render::EvaluateAnimations(store);
	CHECK(x() == 77);

	track()->TimePosition = 2;
	evaluated(8);
	track()->Weight = 0.5f;
	evaluated(4);
	track()->Weight = 1;
	store.GetMutable<scene::Skeleton>(rig.Rig)->PoseScale = 2;
	evaluated(16);
	store.GetMutable<scene::Skeleton>(rig.Rig)->PoseScale = 1;
	track()->InPlace = true;
	evaluated(0);
	track()->InPlace = false;
	evaluated(8);

	// The same name and the same track, with another clip behind them.
	assets::AnimationData faster;
	faster.Duration = 32;
	faster.Channels = {{0, {{0, {}}, {32, core::CFrame(core::Vector3{256, 0, 0})}}}};
	REQUIRE(render::RecordAnimation(store, Name("cadence.move"), faster));
	evaluated(16);

	// A mask that reaches nothing leaves the rest pose.
	scene::AnimationTrackLayer layer;
	layer.Mask = {Name("NoSuchBone")};
	layer.MaskRevision = 1;
	store.Set(rig.Track, layer);
	evaluated(0);
	layer.Mask = {Name("Root")};
	layer.MaskRevision = 2;
	store.Set(rig.Track, layer);
	evaluated(16);

	track()->Playing = false;
	evaluated(0);
	store.DestroyInstance(rig.Animator);
	(void)render::EvaluateAnimations(store);
	CHECK(kept().empty());
}

// Roblox's order is animation, then scripts, then the picture.
TEST_CASE("a script's bone pose covers the animation until the next tick", "[render][animation]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("animation.scripted-pose");
	const auto rig = MakeCadencedRig(store);
	store.GetMutable<scene::AnimationTrack>(rig.Track)->TimePosition = 1;
	render::EvaluateAnimations(store);

	const auto read = [&] {
		core::CFrame pose;
		REQUIRE(store.GetProperty(rig.Bone, Name("Transform"), &pose, sizeof(pose)));
		return pose.Position.X;
	};
	const auto drawn = [&] { return store.Get<scene::Bone>(rig.Bone)->Transform.Position.X; };

	// A client poses a rig the authority owns.
	store.SetAdoptOnly(true);
	const core::CFrame pose(core::Vector3{50, 0, 0});
	REQUIRE(store.SetProperty(rig.Bone, Name("Transform"), &pose, sizeof(pose)));
	CHECK(read() == 50);

	// Every frame before the next tick draws it, and a read gives the
	// animation under it.
	for (int frame = 0; frame < 2; frame++) {
		render::EvaluateAnimations(store);
		CHECK(drawn() == 50);
		CHECK(read() == 4);
	}

	store.AdvanceTick(1.0f / 60.0f);
	render::EvaluateAnimations(store);
	CHECK(drawn() == 4);
	CHECK(read() == 4);
}

// Roblox animates rigs in Workspace and in a ViewportFrame. A template rig
// kept in storage is neither, so its tracks are not sampled.
TEST_CASE("a rig in storage is not animated and one in a ViewportFrame is", "[render][animation]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	gui::RegisterGuiClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("animation.storage");
	scene::InstallServices(store);
	const ecs::Entity storage = scene::ServiceOf(store, ecs::Classes::Find(Name("ServerStorage")));
	const auto stored = MakeCadencedRig(store);
	REQUIRE(store.SetParent(stored.Rig, storage));
	const auto shown = MakeCadencedRig(store);
	REQUIRE(store.SetParent(shown.Rig, scene::WorkspaceOf(store)));
	// A ViewportFrame draws its contents wherever it sits.
	const ecs::Entity viewport = store.CreateInstance(gui::GuiClass("ViewportFrame"), "Preview");
	REQUIRE(store.SetParent(viewport, storage));
	const auto previewed = MakeCadencedRig(store);
	REQUIRE(store.SetParent(previewed.Rig, viewport));
	for (const auto *rig : {&stored, &shown, &previewed})
		store.GetMutable<scene::AnimationTrack>(rig->Track)->TimePosition = 1;
	scene::SyncWorldMembership(store);
	CHECK_FALSE(scene::IsPresented(store, stored.Bone));
	CHECK(scene::IsPresented(store, previewed.Bone));
	CHECK(store.Has<scene::OutsideWorld>(previewed.Bone));

	CHECK(render::EvaluateAnimations(store) == 2);
	CHECK(store.Get<scene::Bone>(stored.Bone)->Transform.Position.X == 0);
	CHECK(store.Get<scene::Bone>(shown.Bone)->Transform.Position.X == 4);
	CHECK(store.Get<scene::Bone>(previewed.Bone)->Transform.Position.X == 4);

	// Taking the rig out of storage animates it on the next sync.
	REQUIRE(store.SetParent(stored.Rig, scene::WorkspaceOf(store)));
	scene::SyncWorldMembership(store);
	store.GetMutable<scene::AnimationTrack>(stored.Track)->TimePosition = 2;
	render::EvaluateAnimations(store);
	CHECK(store.Get<scene::Bone>(stored.Bone)->Transform.Position.X == 8);
}

TEST_CASE("a client's own track hides the authority's track of the same clip", "[render][animation]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("animation.local-shadow");
	const auto own = MakeCadencedRig(store);
	const auto other = MakeCadencedRig(store);
	store.GetMutable<scene::AnimationTrack>(own.Track)->TimePosition = 1;
	store.GetMutable<scene::AnimationTrack>(other.Track)->TimePosition = 2;
	// What a predicting client's `LoadAnimation` makes: a local row of the
	// same clip, a round trip ahead of the authority's.
	const ecs::Entity local =
		store.CreatePredictedInstance(ecs::Classes::Find(Name("AnimationTrack")), "Track");
	store.Set(local, ecs::ClientLocal{});
	REQUIRE(store.SetParent(local, own.Animator));
	scene::AnimationTrack ahead = *store.Get<scene::AnimationTrack>(own.Track);
	ahead.TimePosition = 3;
	store.Set(local, ahead);
	(void)render::EvaluateAnimations(store);
	CHECK(store.Get<scene::Bone>(own.Bone)->Transform.Position.X == 12);
	CHECK(store.Get<scene::Bone>(other.Bone)->Transform.Position.X == 8);
	// Faded out, it still holds the clip: the authority's copy, still playing
	// a round trip late, stays hidden.
	store.GetMutable<scene::AnimationTrack>(local)->Playing = false;
	(void)render::EvaluateAnimations(store);
	CHECK(store.Get<scene::Bone>(own.Bone)->Transform.Position.X == 0);
	CHECK(store.Get<scene::Bone>(other.Bone)->Transform.Position.X == 8);
	CHECK(store.Get<scene::AnimationTrack>(own.Track)->TimePosition == 1);
}

TEST_CASE("animation tracks sample clip channels into bone transforms", "[render][animation]") {
	engine::scene::RegisterSceneClasses();
	engine::render::RegisterPresentationComponents();
	engine::ecs::Store store("animation-presentation");

	const engine::ecs::Entity rig = store.CreateInstance(engine::ecs::Classes::Find(Name("MeshPart")), "Rig");
	store.Set(rig, engine::scene::Skeleton{Name("animation.Rig"), 1, {}});
	const engine::ecs::Entity bone = store.CreateInstance(engine::ecs::Classes::Find(Name("Bone")), "Root");
	REQUIRE(store.SetParent(bone, rig));
	store.Set(bone, engine::scene::Bone{});

	const engine::ecs::Entity animator = store.CreateInstance(engine::scene::AnimatorClass(), "Animator");
	REQUIRE(store.SetParent(animator, rig));
	store.Set(animator, engine::scene::Animator{});
	const engine::ecs::Entity clip =
		store.CreateInstance(engine::ecs::Classes::Find(Name("Animation")), "Move");
	store.Set(clip, engine::scene::AnimationClip{Name("animation.Move"), Name("animation.Rig")});
	const engine::ecs::Entity track =
		store.CreateInstance(engine::ecs::Classes::Find(Name("AnimationTrack")), "Track");
	REQUIRE(store.SetParent(track, animator));
	engine::scene::AnimationTrack playing;
	playing.Clip = clip;
	playing.TimePosition = 0.5f;
	playing.Weight = 1.0f;
	playing.Playing = true;
	store.Set(track, playing);

	engine::assets::AnimationData data;
	data.Duration = 1.0f;
	data.Channels = {{0, {{0.0f, {}}, {1.0f, engine::core::CFrame(engine::core::Vector3{4, 0, 0})}}}};
	REQUIRE(engine::render::RecordAnimation(store, Name("animation.Move"), data));

	CHECK(engine::render::EvaluateAnimations(store) == 1);
	const engine::scene::Bone *posed = store.Get<engine::scene::Bone>(bone);
	REQUIRE(posed != nullptr);
	CHECK(posed->Transform.Position.X == Catch::Approx(2.0f));

	const engine::ecs::Entity buffer =
		store.CreateInstance(engine::ecs::Classes::Find(Name("AnimationBuffer")), "ProceduralMove");
	auto baked = [](float distance) {
		engine::assets::AnimationData animation;
		animation.Duration = 1.0f;
		animation.Channels = {{
			0,
			{{0.0f, {}}, {1.0f, engine::core::CFrame(engine::core::Vector3{distance, 0, 0})}},
		}};
		engine::core::ByteWriter writer;
		REQUIRE(engine::assets::Animation::Write(writer, animation));
		return std::vector<std::byte>(writer.Bytes().begin(), writer.Bytes().end());
	};

	REQUIRE(engine::scene::SetAnimationBuffer(store, buffer, baked(8.0f)));
	store.GetMutable<engine::scene::AnimationClip>(clip)->Buffer = buffer;
	CHECK(engine::render::EvaluateAnimations(store) == 1);
	CHECK(store.Get<engine::scene::Bone>(bone)->Transform.Position.X == Catch::Approx(4.0f));

	// A changed revision is decoded once and replaces the cached pose source.
	REQUIRE(engine::scene::SetAnimationBuffer(store, buffer, baked(12.0f)));
	CHECK(engine::render::EvaluateAnimations(store) == 1);
	CHECK(store.Get<engine::scene::Bone>(bone)->Transform.Position.X == Catch::Approx(6.0f));
}

TEST_CASE(
	"scaled portal animation preserves sampled vertices and reverses without changing clip bytes",
	"[render][animation][portal-animation]"
) {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	ecs::Store source("animated-source"), destination("animated-destination"), returned("animated-return");
	for (auto *store : {&source, &destination, &returned})
		scene::InstallServices(*store);
	const auto player = scene::AddPlayer(source, "animated");
	const auto model = scene::LoadCharacter(source, player);
	const auto root = source.Get<scene::Character>(model)->Root;
	// The character's own R6 skeleton and animator, under a rig name of its own.
	scene::Skeleton renamed = *source.Get<scene::Skeleton>(root);
	renamed.Rig = Name("portal.rig");
	source.Set(root, renamed);
	const auto animator = scene::AnimatorFor(source, root);
	REQUIRE(animator != ecs::NULL_ENTITY);
	const auto clip = source.CreateInstance(ecs::Classes::Find(Name("Animation")), "shared clip");
	const auto buffer = source.CreateInstance(ecs::Classes::Find(Name("AnimationBuffer")), "shared buffer");
	assets::AnimationData animation;
	animation.Duration = 1;
	animation.Channels = {{0, {{0, core::CFrame({0, 0, 0})}, {1, core::CFrame({4, 2, -2})}}}};
	core::ByteWriter encoded;
	REQUIRE(assets::Animation::Write(encoded, animation));
	REQUIRE(scene::SetAnimationBuffer(source, buffer, encoded.Bytes()));
	source.Set(clip, scene::AnimationClip{{}, Name("portal.rig"), buffer});
	const auto track = source.CreateInstance(ecs::Classes::Find(Name("AnimationTrack")), "track");
	source.SetParent(track, animator);
	scene::AnimationTrack playing;
	playing.Clip = clip;
	playing.TimePosition = .5f;
	playing.Weight = 1;
	playing.Playing = true;
	source.Set(track, playing);
	const auto vertex = [](ecs::Store &store, ecs::Entity root, core::Vector3 mesh) {
		REQUIRE(render::EvaluateAnimations(store) == 1);
		scene::ResolveBones(store);
		render::DrawList draw;
		scene::DrawInstance instance;
		instance.Source = root.Id;
		instance.Frame = store.Get<scene::Transform>(root)->Frame;
		instance.HalfExtent = store.Get<scene::Bounds>(root)->HalfExtent;
		draw.Instances.push_back(instance);
		render::CollectSkinPalettes(store, draw);
		REQUIRE(draw.JointFrames.size() == store.Get<scene::Skeleton>(root)->JointCount);
		const auto local = draw.JointFrames[0].PointToWorldSpace(mesh);
		const auto size = instance.HalfExtent * 2;
		return instance.Frame.PointToWorldSpace({local.X * size.X, local.Y * size.Y, local.Z * size.Z});
	};
	const core::Vector3 mesh{.25f, .5f, -.75f};
	const auto original = vertex(source, root, mesh);
	const scene::PortalTransform through{core::CFrame::LookAt({40, 20, 10}, {41, 20, 10}), {}, 2};
	scene::PortalBodyCopy body;
	std::string failure;
	REQUIRE(scene::CapturePortalBody(source, player, body, failure));
	REQUIRE(scene::MapPortalBody(body, through, failure));
	scene::PortalBodyArrival arrived;
	REQUIRE(scene::AdmitPortalBody(destination, body, arrived, failure));
	REQUIRE(destination.Get<scene::Skeleton>(arrived.Root)->PoseScale == Catch::Approx(2));
	// Change the copied sample so evaluation must replace the retained pose.
	destination.Each<scene::Bone>([](ecs::Entity, scene::Bone &value) { value.Transform = {}; });
	const auto mapped = vertex(destination, arrived.Root, mesh);
	CHECK((mapped - through.Point(original)).Magnitude() < 1e-4f);
	REQUIRE(scene::CapturePortalBody(destination, arrived.Player, body, failure));
	const scene::PortalTransform reverse{through.Frame.Inverse(), through.Point(through.Origin), .5f};
	REQUIRE(scene::MapPortalBody(body, reverse, failure));
	scene::PortalBodyArrival back;
	REQUIRE(scene::AdmitPortalBody(returned, body, back, failure));
	REQUIRE(returned.Get<scene::Skeleton>(back.Root)->PoseScale == Catch::Approx(1));
	returned.Each<scene::Bone>([](ecs::Entity, scene::Bone &value) { value.Transform = {}; });
	CHECK((vertex(returned, back.Root, mesh) - original).Magnitude() < 1e-4f);
	returned.Each<const scene::AnimationBuffer>([&](ecs::Entity, const scene::AnimationBuffer &value) {
		CHECK(std::ranges::equal(value.Data, encoded.Bytes()));
	});
}

TEST_CASE(
	"pose cadence retains bones while semantic animation matches full-fidelity playback",
	"[render][animation][cadence]"
) {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	ecs::Store full("pose.full"), throttled("pose.throttled");
	const auto reference = MakeCadencedRig(full);
	const auto reduced = MakeCadencedRig(throttled);
	const auto policy = PosePolicy();
	throttled.Set(reduced.Rig, policy);
	float previousPose = 0;
	uint64_t skipped = 0;
	for (uint64_t tick = 1; tick <= 32; ++tick) {
		full.AdvanceTick(0.125f);
		throttled.AdvanceTick(0.125f);
		REQUIRE(scene::AdvanceAnimationTracks(full) == 1);
		REQUIRE(scene::AdvanceAnimationTracks(throttled) == 1);
		CHECK(
			full.Get<scene::AnimationTrack>(reference.Track)->TimePosition ==
			throttled.Get<scene::AnimationTrack>(reduced.Track)->TimePosition
		);
		CHECK(
			full.Get<scene::AnimationTrack>(reference.Track)->Weight ==
			throttled.Get<scene::AnimationTrack>(reduced.Track)->Weight
		);
		const auto *history = throttled.Resource<scene::PoseCadenceHistory>();
		const scene::DomainCadenceState state =
			history == nullptr ? scene::DomainCadenceState{} : history->Poses.at(reduced.Animator);
		const auto due =
			scene::CadenceDue(policy, state, scene::UpdateDomain::VisualPose, tick, policy.Revision);
		REQUIRE(render::EvaluateAnimations(full) == 1);
		(void)render::EvaluateAnimations(throttled);
		history = throttled.Resource<scene::PoseCadenceHistory>();
		REQUIRE(history != nullptr);
		const auto pose = throttled.Get<scene::Bone>(reduced.Bone)->Transform.Position.X;
		if (due.Due) {
			CHECK(pose == full.Get<scene::Bone>(reference.Bone)->Transform.Position.X);
			CHECK(history->Evaluated == 1);
			CHECK(history->Skipped == 0);
		} else {
			CHECK(pose == previousPose);
			CHECK(history->Evaluated == 0);
			CHECK(history->Skipped == 1);
			skipped++;
		}
		CHECK(history->MaximumAgeTicks <= 8);
		previousPose = pose;
	}
	CHECK(skipped >= 20);
}

TEST_CASE(
	"combat promotion samples current time before the next periodic pose slot", "[render][animation][cadence]"
) {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("pose.combat");
	const auto rig = MakeCadencedRig(store);
	auto policy = PosePolicy();
	store.Set(rig.Animator, policy);
	store.AdvanceTick(0.125f);
	REQUIRE(scene::AdvanceAnimationTracks(store) == 1);
	REQUIRE(render::EvaluateAnimations(store) == 1);
	uint64_t retainedTick = 0;
	for (uint64_t tick = 2; tick < 8; ++tick) {
		store.AdvanceTick(0.125f);
		REQUIRE(scene::AdvanceAnimationTracks(store) == 1);
		if (render::EvaluateAnimations(store) == 0) {
			retainedTick = tick;
			break;
		}
	}
	REQUIRE(retainedTick != 0);
	const float semanticTime = store.Get<scene::AnimationTrack>(rig.Track)->TimePosition;
	REQUIRE(store.Get<scene::Bone>(rig.Bone)->Transform.Position.X != semanticTime * 4);
	store.GetMutable<scene::UpdateCadence>(rig.Animator)->CriticalReasons =
		static_cast<uint32_t>(scene::UpdateCriticality::Combat);
	REQUIRE(render::EvaluateAnimations(store) == 1);
	CHECK(store.Get<scene::Bone>(rig.Bone)->Transform.Position.X == semanticTime * 4);
	CHECK(store.Get<scene::AnimationTrack>(rig.Track)->TimePosition == semanticTime);
	REQUIRE(store.Resource<scene::PoseCadenceHistory>() != nullptr);
	CHECK(store.Resource<scene::PoseCadenceHistory>()->Promotions == 1);
	CHECK(
		store.Resource<scene::PoseCadenceHistory>()->Poses.at(rig.Animator).LastCommittedTick == retainedTick
	);
	store.GetMutable<scene::UpdateCadence>(rig.Animator)->CriticalReasons = 0;
	for (int held = 0; held < 2; ++held) {
		store.AdvanceTick(0.125f);
		REQUIRE(scene::AdvanceAnimationTracks(store) == 1);
		REQUIRE(render::EvaluateAnimations(store) == 1);
		CHECK(
			store.Get<scene::Bone>(rig.Bone)->Transform.Position.X ==
			store.Get<scene::AnimationTrack>(rig.Track)->TimePosition * 4
		);
	}
}

TEST_CASE(
	"ownership projectiles and animator requirements preserve full-fidelity poses",
	"[render][animation][cadence]"
) {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	for (int requirement = 0; requirement < 5; ++requirement) {
		ecs::Store store("pose.required");
		const auto rig = MakeCadencedRig(store);
		auto policy = PosePolicy();
		store.Set(rig.Rig, policy);
		if (requirement == 0) {
			const auto owner = store.CreateInstance(ecs::Classes::Find(Name("Player")), "Owner");
			store.Set(rig.Rig, scene::NetworkOwner{owner});
		}
		if (requirement == 1) {
			// A model some player's roster keeps.
			store.Set(rig.Rig, scene::Character{rig.Rig, {}});
			store.Set(rig.Rig, scene::RosterMember{});
		}
		if (requirement == 2) store.GetMutable<scene::Animator>(rig.Animator)->EvaluationThrottled = false;
		if (requirement == 3) store.GetMutable<scene::Animator>(rig.Animator)->RootMotion = true;
		if (requirement == 4)
			store.GetMutable<scene::UpdateCadence>(rig.Rig)->CriticalReasons =
				static_cast<uint32_t>(scene::UpdateCriticality::Projectile);
		for (int tick = 0; tick < 10; ++tick) {
			store.AdvanceTick(0.125f);
			REQUIRE(scene::AdvanceAnimationTracks(store) == 1);
			REQUIRE(render::EvaluateAnimations(store) == 1);
			CHECK(
				store.Get<scene::Bone>(rig.Bone)->Transform.Position.X ==
				store.Get<scene::AnimationTrack>(rig.Track)->TimePosition * 4
			);
		}
		CHECK(store.Resource<scene::PoseCadenceHistory>()->Skipped == 0);
	}
}

TEST_CASE(
	"cadenced poses retry missing content and replicas never advance semantic time",
	"[render][animation][cadence]"
) {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("pose.retry");
	const auto rig = MakeCadencedRig(store);
	store.Set(rig.Rig, PosePolicy());
	store.GetMutable<scene::AnimationTrack>(rig.Track)->TimePosition = 0.5f;
	REQUIRE(render::EvaluateAnimations(store) == 1);
	const float retained = store.Get<scene::Bone>(rig.Bone)->Transform.Position.X;
	store.GetMutable<scene::AnimationClip>(rig.Clip)->Asset = Name("cadence.pending");
	for (int tick = 0; tick < 16; ++tick)
		store.AdvanceTick(0.125f);
	store.GetMutable<scene::AnimationTrack>(rig.Track)->TimePosition = 2;
	const auto generation = store.Resource<scene::PoseCadenceHistory>()->Poses.at(rig.Animator).Generation;
	CHECK(render::EvaluateAnimations(store) == 0);
	CHECK(store.Get<scene::Bone>(rig.Bone)->Transform.Position.X == retained);
	CHECK(store.Resource<scene::PoseCadenceHistory>()->Poses.at(rig.Animator).Generation == generation);
	CHECK(store.Resource<scene::PoseCadenceHistory>()->Unavailable == 1);
	assets::AnimationData arrived;
	arrived.Duration = 32;
	arrived.Channels = {{0, {{0, {}}, {32, core::CFrame(core::Vector3{128, 0, 0})}}}};
	REQUIRE(render::RecordAnimation(store, Name("cadence.pending"), arrived));
	store.SetAdoptOnly(true);
	REQUIRE(render::EvaluateAnimations(store) == 1);
	CHECK(store.Get<scene::Bone>(rig.Bone)->Transform.Position.X == 8);
	CHECK(store.Get<scene::AnimationTrack>(rig.Track)->TimePosition == 2);
	CHECK(store.Resource<scene::PoseCadenceHistory>()->Poses.at(rig.Animator).Generation == generation + 1);
	store.SetAdoptOnly(false);
	store.DestroyInstance(rig.Animator);
	(void)render::EvaluateAnimations(store);
	CHECK(store.Resource<scene::PoseCadenceHistory>()->Poses.empty());
}

TEST_CASE("root motion takes the weighted planar movement out of the root joint", "[render][animation]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("animation.root-motion-pose");
	const auto rig = MakeCadencedRig(store);
	store.GetMutable<scene::AnimationTrack>(rig.Track)->TimePosition = 8;
	const auto poseAt = [&](bool rootMotion, float weight) {
		auto *driver = store.GetMutable<scene::Animator>(rig.Animator);
		driver->RootMotion = rootMotion;
		driver->RootMotionWeight = weight;
		(void)render::EvaluateAnimations(store);
		return store.Get<scene::Bone>(rig.Bone)->Transform.Position.X;
	};
	CHECK(poseAt(false, 1) == Catch::Approx(32));
	CHECK(poseAt(true, 1) == Catch::Approx(0).margin(1e-4));
	CHECK(poseAt(true, 0.5f) == Catch::Approx(16));
}

TEST_CASE(
	"a masked track poses only its bones and an additive track offsets the blend", "[render][animation]"
) {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("animation-layers");

	const ecs::Entity rig = store.CreateInstance(ecs::Classes::Find(Name("MeshPart")), "Rig");
	store.Set(rig, scene::Skeleton{Name("layers.Rig"), 2, {}});
	const ecs::Entity root = store.CreateInstance(scene::BoneClass(), "Root");
	REQUIRE(store.SetParent(root, rig));
	const ecs::Entity arm = store.CreateInstance(scene::BoneClass(), "Arm");
	REQUIRE(store.SetParent(arm, root));
	scene::Bone armBone;
	armBone.Joint = 1;
	armBone.ParentJoint = 0;
	store.Set(arm, armBone);
	const ecs::Entity animator = store.CreateInstance(scene::AnimatorClass(), "Animator");
	REQUIRE(store.SetParent(animator, rig));

	// Both joints slide 4 studs along X over one second.
	const core::CFrame moved(core::Vector3{4, 0, 0});
	assets::AnimationData slide;
	slide.Duration = 1.0f;
	slide.Channels = {{0, {{0.0f, {}}, {1.0f, moved}}}, {1, {{0.0f, {}}, {1.0f, moved}}}};
	REQUIRE(render::RecordAnimation(store, Name("layers.Slide"), slide));
	const ecs::Entity clip = store.CreateInstance(ecs::Classes::Find(Name("Animation")), "Slide");
	store.Set(clip, scene::AnimationClip{Name("layers.Slide"), Name("layers.Rig")});

	const ecs::Entity track = store.CreateInstance(ecs::Classes::Find(Name("AnimationTrack")), "Track");
	REQUIRE(store.SetParent(track, animator));
	scene::AnimationTrack playing;
	playing.Clip = clip;
	playing.TimePosition = 0.5f;
	playing.Weight = 1.0f;
	playing.Playing = true;
	store.Set(track, playing);

	const std::array mask{Name("Arm")};
	REQUIRE(scene::SetAnimationTrackMask(store, track, mask, false));
	(void)render::EvaluateAnimations(store);
	CHECK(store.Get<scene::Bone>(root)->Transform.Position.X == Catch::Approx(0.0f));
	CHECK(store.Get<scene::Bone>(arm)->Transform.Position.X == Catch::Approx(2.0f));

	// Listing the root with its descendants reaches the arm as well.
	const std::array rootOnly{Name("Root")};
	REQUIRE(scene::SetAnimationTrackMask(store, track, rootOnly, true));
	(void)render::EvaluateAnimations(store);
	CHECK(store.Get<scene::Bone>(root)->Transform.Position.X == Catch::Approx(2.0f));
	CHECK(store.Get<scene::Bone>(arm)->Transform.Position.X == Catch::Approx(2.0f));
	REQUIRE(scene::SetAnimationTrackMask(store, track, {}, false));

	// An additive clip whose first key is already 10 studs out adds only its
	// change from that key, scaled by weight, on top of the override pose.
	assets::AnimationData offset;
	offset.Duration = 1.0f;
	offset.Channels = {
		{0, {{0.0f, core::CFrame(core::Vector3{10, 0, 0})}, {1.0f, core::CFrame(core::Vector3{12, 0, 0})}}}
	};
	REQUIRE(render::RecordAnimation(store, Name("layers.Offset"), offset));
	const ecs::Entity additiveClip = store.CreateInstance(ecs::Classes::Find(Name("Animation")), "Offset");
	store.Set(additiveClip, scene::AnimationClip{Name("layers.Offset"), Name("layers.Rig")});
	const ecs::Entity additive = store.CreateInstance(ecs::Classes::Find(Name("AnimationTrack")), "Additive");
	REQUIRE(store.SetParent(additive, animator));
	scene::AnimationTrack layered = playing;
	layered.Clip = additiveClip;
	layered.TimePosition = 1.0f;
	layered.Weight = 0.5f;
	layered.BlendMode = scene::AnimationBlendMode::Additive;
	store.Set(additive, layered);
	(void)render::EvaluateAnimations(store);
	CHECK(store.Get<scene::Bone>(root)->Transform.Position.X == Catch::Approx(3.0f));
	CHECK(store.Get<scene::Bone>(arm)->Transform.Position.X == Catch::Approx(2.0f));
}

// A sweep to a sudden change of clip: with an inertialised transition the bone
// goes on from where it was at the speed it had, and is on the new clip exactly
// when the time asked for is up.
TEST_CASE("an inertialised change of clip has no step in place or speed", "[render][animation]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	const auto run = [](float seconds, float step) {
		ecs::Store store("animation.inertia");
		const auto rig = MakeCadencedRig(store);
		// The first clip moves 4 metres a second along X. The second stands at
		// Y 2, turned a quarter.
		assets::AnimationData still;
		still.Duration = 8;
		const core::CFrame there =
			core::CFrame(core::Vector3{0, 2, 0}) * core::CFrame::FromAxisAngle(core::Vector3::YAxis, 1.5f);
		still.Channels = {{0, {{0, there}, {8, there}}}};
		REQUIRE(render::RecordAnimation(store, Name("inertia.still"), still));
		const ecs::Entity clip = store.CreateInstance(ecs::Classes::Find(Name("Animation")), "Still");
		store.Set(clip, scene::AnimationClip{Name("inertia.still"), Name("cadence.rig")});
		store.GetMutable<scene::AnimationTrack>(rig.Track)->Inertial = true;

		std::vector<core::CFrame> drawn;
		// The change comes a tenth of a second in, at any frame rate.
		const int before = static_cast<int>(std::lround(0.1f / step));
		const int total = before + static_cast<int>(std::lround(0.6f / step));
		for (int frame = 0; frame < total; frame++) {
			store.AdvanceTick(step);
			scene::AnimationTrack &track = *store.GetMutable<scene::AnimationTrack>(rig.Track);
			track.TimePosition += step;
			if (frame == before) {
				track.Clip = clip;
				track.TimePosition = 0;
				if (seconds > 0) scene::RequestTransition(track, seconds);
			}
			(void)render::EvaluateAnimations(store);
			drawn.push_back(store.Get<scene::Bone>(rig.Bone)->Transform);
		}
		return drawn;
	};
	const auto most = [](const std::vector<core::CFrame> &drawn) {
		float step = 0;
		for (size_t frame = 1; frame < drawn.size(); frame++)
			step = std::max(step, (drawn[frame].Position - drawn[frame - 1].Position).Magnitude());
		return step;
	};
	constexpr float STEP = 1.0f / 120.0f;
	constexpr size_t CHANGE = 12;
	const auto cut = run(0.0f, STEP), carried = run(0.3f, STEP);
	// Cut, the bone jumps the whole 2 metres in a frame. Carried, the fastest
	// frame is a quintic's: 1.875 times the mean speed of the crossing, on top
	// of the 4 metres a second it already had the other way.
	CHECK(most(cut) > 1.9f);
	CHECK(most(carried) < std::hypot(1.875f * 2.0f / 0.3f, 4.0f) * STEP * 1.02f);
	// The frame of the change goes on at 4 metres a second along X.
	const core::Vector3 onward = carried[CHANGE].Position - carried[CHANGE - 1].Position;
	CHECK(onward.X == Catch::Approx(4.0f * STEP).epsilon(0.05));
	CHECK(std::abs(onward.Y) < 0.002f);
	// Speed changes a little a frame, and never by the 4 it would lose in a cut.
	for (size_t frame = CHANGE + 1; frame + 1 < carried.size(); frame++) {
		const core::Vector3 change = (carried[frame + 1].Position - carried[frame].Position) -
									 (carried[frame].Position - carried[frame - 1].Position);
		INFO("frame " << frame);
		CHECK(change.Magnitude() / STEP < 1.5f);
	}
	// It lands: exactly on the clip after 0.3 seconds, and stays.
	for (size_t frame = CHANGE + 37; frame < carried.size(); frame++) {
		CHECK(carried[frame].Position.X == Catch::Approx(0).margin(1e-4));
		CHECK(carried[frame].Position.Y == Catch::Approx(2).margin(1e-4));
		CHECK(std::abs(carried[frame].QuaternionY) == Catch::Approx(std::sin(0.75f)).margin(1e-4));
	}
	// The path is the clock's, not the frame rate's: the same height at the same
	// time since the change. Along X the slower run saw the change up to three of
	// these steps later, so it starts from that much farther on.
	const auto coarse = run(0.3f, STEP * 4);
	for (size_t frame = 0; frame < 12; frame++) {
		INFO("coarse frame " << frame);
		const core::Vector3 apart =
			coarse[CHANGE / 4 + frame].Position - carried[CHANGE + frame * 4].Position;
		CHECK(std::abs(apart.X) < 4.0f * 3.0f * STEP * 1.05f);
		CHECK(std::abs(apart.Y) < 2e-3f);
	}
}

// A clip kept compressed poses within its bound of its keys, its curves reach
// `AnimatorSamples`, and a track playing in place keeps its travel to itself.
TEST_CASE("compressed clips, curves and playing in place reach the evaluator", "[render][animation]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("animation.compressed");
	const auto rig = MakeCadencedRig(store);
	assets::MeshJoint joint;
	joint.Name = "Root";
	assets::AnimationData walk;
	walk.Duration = 1;
	assets::AnimationChannel channel{0, {}};
	assets::AnimationCurve curve;
	curve.Name = "Contact";
	for (int key = 0; key <= 30; key++) {
		const float time = static_cast<float>(key) / 30.0f;
		channel.Keys.push_back(
			{time, core::CFrame(core::Vector3{0, 0.2f * std::sin(time * 6.28f), -3 * time})}
		);
		curve.Keys.push_back({time, time});
	}
	walk.Channels = {channel};
	walk.Curves = {curve};
	assets::CompressedAnimation packed;
	std::string error;
	const std::vector<assets::MeshJoint> joints{joint};
	REQUIRE(assets::CompressAnimation(joints, walk, {.MaximumError = 0.002f}, packed, error));
	REQUIRE(render::RecordAnimation(store, Name("cadence.move"), assets::PlayableClip(std::move(packed))));
	REQUIRE(render::FindAnimation(store, Name("cadence.move")) != nullptr);

	for (const float time : {0.0f, 0.21f, 0.5f, 0.77f, 1.0f}) {
		store.GetMutable<scene::AnimationTrack>(rig.Track)->TimePosition = time;
		(void)render::EvaluateAnimations(store);
		const core::Vector3 posed = store.Get<scene::Bone>(rig.Bone)->Transform.Position;
		CHECK(posed.Z == Catch::Approx(-3 * time).margin(0.004));
		CHECK(posed.Y == Catch::Approx(0.2f * std::sin(time * 6.28f)).margin(0.006));
		const scene::AnimatorSample *sample = scene::AnimatorSampleOf(store, rig.Animator);
		REQUIRE(sample != nullptr);
		REQUIRE(sample->Find(Name("Contact")) != nullptr);
		CHECK(sample->Find(Name("Contact"))->Value == Catch::Approx(time).margin(0.01));
		CHECK(sample->Find(Name("Contact"))->Weight == Catch::Approx(1));
	}
	store.GetMutable<scene::AnimationTrack>(rig.Track)->InPlace = true;
	store.GetMutable<scene::AnimationTrack>(rig.Track)->TimePosition = 0.5f;
	(void)render::EvaluateAnimations(store);
	const core::Vector3 held = store.Get<scene::Bone>(rig.Bone)->Transform.Position;
	CHECK(std::abs(held.Z) < 1e-3f);
	// The travel left out of the pose is still told: three metres a second.
	const scene::AnimatorSample *sample = scene::AnimatorSampleOf(store, rig.Animator);
	REQUIRE(sample != nullptr);
	CHECK(sample->RootVelocity.Z == Catch::Approx(-3).epsilon(0.05));
}

// A face shaped by clip curves must not jump where a bone would not. What the
// clips say as a fact, such as a planted foot, changes with the clip.
TEST_CASE("an inertialised change of clip carries its curves", "[render][animation]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("animation.curves");
	const auto rig = MakeCadencedRig(store);
	const auto clip = [&](const char *name, const char *curve, float value) {
		assets::AnimationData data;
		data.Duration = 8;
		data.Channels = {{0, {{0, {}}, {8, {}}}}};
		data.Curves = {{"jawOpen", {{0, value}, {8, value}}}, {curve, {{0, 1}, {8, 1}}}};
		REQUIRE(render::RecordAnimation(store, Name(name), data));
		const ecs::Entity made = store.CreateInstance(ecs::Classes::Find(Name("Animation")), name);
		store.Set(made, scene::AnimationClip{Name(name), Name("cadence.rig")});
		return made;
	};
	const ecs::Entity open = clip("curves.open", "OnlyBefore", 1), shut = clip("curves.shut", "OnlyAfter", 0);
	store.GetMutable<scene::AnimationTrack>(rig.Track)->Inertial = true;
	store.GetMutable<scene::AnimationTrack>(rig.Track)->Clip = open;
	float last = 1.0f, after = 0.0f;
	for (int frame = 0; frame < 40; frame++) {
		store.AdvanceTick(0.01f);
		scene::AnimationTrack &track = *store.GetMutable<scene::AnimationTrack>(rig.Track);
		if (frame == 5) {
			track.Clip = shut;
			scene::RequestTransition(track, 0.3f);
		}
		(void)render::EvaluateAnimations(store);
		const scene::AnimatorSample *sample = scene::AnimatorSampleOf(store, rig.Animator);
		REQUIRE(sample != nullptr);
		const scene::AnimatorCurve *jaw = sample->Find(Name("jawOpen"));
		REQUIRE(jaw != nullptr);
		INFO("frame " << frame);
		CHECK(jaw->Now == Catch::Approx(frame < 5 ? 1 : 0));
		CHECK(jaw->Value <= last + 1e-5f);
		// 1.875 times the mean rate is the quintic's fastest.
		CHECK(last - jaw->Value < 1.875f * 0.01f / 0.3f * 1.05f);
		last = jaw->Value;
		if (frame < 5) continue;
		const scene::AnimatorCurve *gone = sample->Find(Name("OnlyBefore"));
		const scene::AnimatorCurve *come = sample->Find(Name("OnlyAfter"));
		REQUIRE(come != nullptr);
		CHECK(come->Value == Catch::Approx(1));
		CHECK(come->Weight >= after);
		CHECK(come->Weight + (gone != nullptr ? gone->Weight : 0.0f) == Catch::Approx(1).margin(1e-4));
		after = come->Weight;
	}
	CHECK(last == Catch::Approx(0).margin(1e-5));
	CHECK(after == Catch::Approx(1));
	CHECK(scene::AnimatorSampleOf(store, rig.Animator)->Find(Name("OnlyBefore")) == nullptr);
}
