// Where a rig's pose is driven from, and the one refusal this module makes.
//
// The resolution cases are the point: an animator finds its rig through the
// tree or through a handle, and a rig finds its animator without either side
// keeping a back-pointer that could go stale.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <string>
#include <tuple>
#include <vector>

TEST_SUITE_ID("engine.scene.animation")
TEST_DEPENDS("engine.ecs.scheduler")

using engine::core::Name;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::scene::AnimationBuffer;
using engine::scene::AnimationClip;
using engine::scene::AnimationPriority;
using engine::scene::AnimationTrack;
using engine::scene::Animator;
using engine::scene::AnimatorClass;
using engine::scene::AnimatorFor;
using engine::scene::ClipFitsRig;
using engine::scene::RegisterSceneClasses;
using engine::scene::RigFor;
using engine::scene::Skeleton;

namespace {
	Entity MakeRig(Store &store, std::string_view name, const char *label) {
		const Entity rig = store.CreateInstance(Classes::Find(Name("MeshPart")), label);
		store.Set(rig, Skeleton{Name(name), 4, {}});
		return rig;
	}
}

TEST_CASE("an animator finds the rig it is parented into", "[scene][animation]") {
	// Roblox's arrangement: an `Animator` under a `Humanoid` under the model,
	// with the skinned mesh a sibling. Nothing names anything.
	RegisterSceneClasses();
	Store store("animation_test.tree");

	const Entity model = store.CreateInstance(Classes::Find(Name("Model")), "Character");
	const Entity rig = MakeRig(store, "animation_test.Fox", "Body");
	REQUIRE(store.SetParent(rig, model));

	const Entity animator = store.CreateInstance(AnimatorClass(), "Animator");
	REQUIRE(store.SetParent(animator, rig));
	store.Set(animator, Animator{});

	CHECK(RigFor(store, animator) == rig);
	CHECK(AnimatorFor(store, rig) == animator);
}

TEST_CASE("an animator beside the rig is still its animator", "[scene][animation]") {
	// The parent's subtree, which is where a `Humanoid`'s animator actually sits.
	RegisterSceneClasses();
	Store store("animation_test.sibling");

	const Entity model = store.CreateInstance(Classes::Find(Name("Model")), "Character");
	const Entity rig = MakeRig(store, "animation_test.Fox", "Body");
	REQUIRE(store.SetParent(rig, model));

	const Entity animator = store.CreateInstance(AnimatorClass(), "Animator");
	REQUIRE(store.SetParent(animator, model));

	Animator driver;
	driver.Rig = rig;
	store.Set(animator, driver);

	CHECK(RigFor(store, animator) == rig);
	CHECK(AnimatorFor(store, rig) == animator);
}

TEST_CASE("a named rig beats the one the tree would find", "[scene][animation]") {
	// Naming one is the explicit case and the walk is the convenience, so the
	// handle has to win even when the animator sits inside a different rig.
	RegisterSceneClasses();
	Store store("animation_test.named");

	const Entity near = MakeRig(store, "animation_test.Near", "Near");
	const Entity far = MakeRig(store, "animation_test.Far", "Far");

	const Entity animator = store.CreateInstance(AnimatorClass(), "Animator");
	REQUIRE(store.SetParent(animator, near));

	Animator driver;
	driver.Rig = far;
	store.Set(animator, driver);

	CHECK(RigFor(store, animator) == far);
	CHECK(AnimatorFor(store, near) == NULL_ENTITY);
}

TEST_CASE("a handle naming something that is not a rig falls back to the tree", "[scene][animation]") {
	// A rig destroyed under a script leaves a stale handle behind, and the
	// useful answer is the one the tree still says rather than nothing at all.
	RegisterSceneClasses();
	Store store("animation_test.stale");

	const Entity rig = MakeRig(store, "animation_test.Fox", "Body");
	const Entity animator = store.CreateInstance(AnimatorClass(), "Animator");
	REQUIRE(store.SetParent(animator, rig));

	Animator driver;
	driver.Rig = store.CreateInstance(Classes::Find(Name("Part")), "NotARig");
	store.Set(animator, driver);

	CHECK(RigFor(store, animator) == rig);
}

TEST_CASE("a rig with nothing driving it answers nothing", "[scene][animation]") {
	RegisterSceneClasses();
	Store store("animation_test.none");

	const Entity rig = MakeRig(store, "animation_test.Fox", "Body");
	CHECK(AnimatorFor(store, rig) == NULL_ENTITY);

	const Entity part = store.CreateInstance(Classes::Find(Name("Part")), "Plain");
	CHECK(AnimatorFor(store, part) == NULL_ENTITY);
}

TEST_CASE("a clip authored for one rig refuses another", "[scene][animation]") {
	// The one refusal, stated once so that the handler and an editor's preview
	// cannot disagree about the permissive case.
	Skeleton fox;
	fox.Rig = Name("animation_test.Fox");

	Skeleton dragon;
	dragon.Rig = Name("animation_test.Dragon");

	AnimationClip walk;
	walk.Asset = Name("animation_test.Walk");
	walk.Rig = Name("animation_test.Fox");

	CHECK(ClipFitsRig(walk, fox));
	CHECK_FALSE(ClipFitsRig(walk, dragon));

	// A clip that names no rig plays anywhere, which is what an author gets
	// before anybody has said otherwise.
	AnimationClip anywhere;
	anywhere.Asset = Name("animation_test.Nod");
	CHECK(ClipFitsRig(anywhere, fox));
	CHECK(ClipFitsRig(anywhere, dragon));
}

TEST_CASE("a track is a row and survives a snapshot", "[scene][animation]") {
	// The whole reason a track is an instance rather than a userdata: playback
	// state saves and replicates with no machinery of its own.
	RegisterSceneClasses();
	Store source("animation_test.track.source");

	const Entity track = source.CreateInstance(Classes::Find(Name("AnimationTrack")), "Walk");

	AnimationTrack playing;
	playing.TimePosition = 1.25f;
	playing.Speed = 2.0f;
	playing.Weight = 0.5f;
	playing.Priority = AnimationPriority::Movement;
	playing.Looped = true;
	playing.Playing = true;
	source.Set(track, playing);

	engine::core::ByteWriter writer;
	REQUIRE(source.Save(writer));

	Store restored("animation_test.track.restored");
	engine::core::ByteReader reader(writer.Bytes());
	REQUIRE(restored.Load(reader));

	const AnimationTrack *back = restored.Get<AnimationTrack>(track);
	REQUIRE(back != nullptr);
	CHECK(back->TimePosition == 1.25f);
	CHECK(back->Speed == 2.0f);
	CHECK(back->Priority == AnimationPriority::Movement);
	CHECK(back->Looped);
	CHECK(back->Playing);
}

TEST_CASE("a track with a layer or a flag that does not exist is refused", "[scene][animation][hostile]") {
	RegisterSceneClasses();
	const auto &type = engine::ecs::Components::Describe(engine::ecs::Components::Of<AnimationTrack>());
	std::array<AnimationTrack, 2> tracks;
	tracks[1].Priority = AnimationPriority::Override;
	tracks[1].Looped = true;
	engine::core::ByteWriter writer;
	type.Write(writer, tracks.data(), tracks.size());
	const std::vector<std::byte> good(writer.Bytes().begin(), writer.Bytes().end());

	const auto reads = [&](const std::vector<std::byte> &bytes) {
		std::array<AnimationTrack, 2> back;
		engine::core::ByteReader reader(bytes);
		type.Read(reader, back.data(), back.size());
		return !reader.Failed() && reader.AtEnd() && back[1].Priority == AnimationPriority::Override &&
			   back[1].Looped;
	};
	CHECK(reads(good));
	for (const size_t field :
		 {offsetof(AnimationTrack, Priority),
		  offsetof(AnimationTrack, BlendMode),
		  offsetof(AnimationTrack, Looped),
		  offsetof(AnimationTrack, Playing),
		  offsetof(AnimationTrack, Stopping),
		  offsetof(AnimationTrack, InPlace),
		  offsetof(AnimationTrack, Inertial)}) {
		CAPTURE(field);
		std::vector<std::byte> bad = good;
		bad[sizeof(AnimationTrack) + field] = std::byte{200};
		CHECK_FALSE(reads(bad));
	}
}

TEST_CASE("a rig with more joints than a rig may hold is refused", "[scene][animation][hostile]") {
	RegisterSceneClasses();
	const auto &type = engine::ecs::Components::Describe(engine::ecs::Components::Of<Skeleton>());
	const auto reads = [&](uint16_t joints) {
		const Skeleton rig{Name("animation_test.rig"), joints, {}};
		engine::core::ByteWriter writer;
		type.Write(writer, &rig, 1);
		Skeleton back;
		engine::core::ByteReader reader(writer.Bytes());
		type.Read(reader, &back, 1);
		return !reader.Failed();
	};
	CHECK(reads(engine::scene::MAX_JOINTS));
	CHECK_FALSE(reads(engine::scene::MAX_JOINTS + 1));
}

TEST_CASE("a clip's names and buffer reference survive a snapshot", "[scene][animation]") {
	// `AnimationClip` holds two `core::Name`s, so it is registered with a
	// hand-written pair. Interning a fresh string between the halves shifts every
	// id assigned afterwards, which is what makes this case prove anything.
	RegisterSceneClasses();
	Store source("animation_test.clip.source");

	const Entity clip = source.CreateInstance(Classes::Find(Name("Animation")), "Walk");
	const Entity buffer = source.CreateInstance(Classes::Find(Name("AnimationBuffer")), "WalkData");
	const std::array data{std::byte{0x41}, std::byte{0x41}, std::byte{0x4e}, std::byte{0x31}};
	REQUIRE(engine::scene::SetAnimationBuffer(source, buffer, data));
	AnimationClip authored;
	authored.Asset = Name("animation_test.WalkAsset");
	authored.Rig = Name("animation_test.Fox");
	authored.Buffer = buffer;
	source.Set(clip, authored);

	engine::core::ByteWriter writer;
	REQUIRE(source.Save(writer));

	const Name shifter("animation_test.ShiftsTheIdSpace");
	CHECK(shifter.IsValid());

	Store restored("animation_test.clip.restored");
	engine::core::ByteReader reader(writer.Bytes());
	REQUIRE(restored.Load(reader));

	const AnimationClip *back = restored.Get<AnimationClip>(clip);
	REQUIRE(back != nullptr);
	CHECK(back->Asset.Text() == "animation_test.WalkAsset");
	CHECK(back->Rig.Text() == "animation_test.Fox");
	CHECK(back->Buffer == buffer);
	const AnimationBuffer *restoredBuffer = restored.Get<AnimationBuffer>(buffer);
	REQUIRE(restoredBuffer != nullptr);
	CHECK(restoredBuffer->Data == std::vector<std::byte>(data.begin(), data.end()));
	CHECK(restoredBuffer->Revision == 1);
}

TEST_CASE("an animation buffer revises only when its bytes change", "[scene][animation]") {
	RegisterSceneClasses();
	Store store("animation_test.buffer");
	const Entity entity = store.CreateInstance(Classes::Find(Name("AnimationBuffer")), "Clip");
	const std::array first{std::byte{1}, std::byte{2}};
	const std::array second{std::byte{1}, std::byte{3}};

	REQUIRE(engine::scene::SetAnimationBuffer(store, entity, first));
	CHECK(store.Get<AnimationBuffer>(entity)->Revision == 1);
	REQUIRE(engine::scene::SetAnimationBuffer(store, entity, first));
	CHECK(store.Get<AnimationBuffer>(entity)->Revision == 1);
	REQUIRE(engine::scene::SetAnimationBuffer(store, entity, second));
	CHECK(store.Get<AnimationBuffer>(entity)->Revision == 2);
	// An escaped type is encoded whole on every publish.
	CHECK_FALSE(store.ComponentMutationEscaped(engine::ecs::Components::Of<AnimationBuffer>()));
}

TEST_CASE("playing tracks advance and fade on fixed world time", "[scene][animation]") {
	RegisterSceneClasses();
	Store store("animation_test.advance");
	store.AdvanceTick(0.1f);
	const Entity track = store.CreateInstance(Classes::Find(Name("AnimationTrack")), "Walk");
	AnimationTrack state;
	state.Playing = true;
	state.Speed = 2.0f;
	state.Weight = 0.0f;
	state.WeightTarget = 1.0f;
	state.FadeTime = 0.5f;
	store.Set(track, state);

	CHECK(engine::scene::AdvanceAnimationTracks(store) == 1);
	const AnimationTrack *advanced = store.Get<AnimationTrack>(track);
	REQUIRE(advanced != nullptr);
	CHECK(advanced->TimePosition == 0.2f);
	CHECK(advanced->Weight == 0.2f);
}

TEST_CASE(
	"the semantic animation installer is idempotent orders after scripts and respects replica ownership",
	"[scene][animation]"
) {
	RegisterSceneClasses();
	Store store("animation_test.installed");
	const Entity track = store.CreateInstance(Classes::Find(Name("AnimationTrack")), "Walk");
	store.GetMutable<AnimationTrack>(track)->FadeTime = 1;
	// A track this client loaded itself, as `LoadAnimation` makes one on a replica.
	const Entity local = store.CreatePredictedInstance(Classes::Find(Name("AnimationTrack")), "Walk");
	store.Set(local, engine::ecs::ClientLocal{});
	CHECK(engine::scene::LocalAnimationTrack(store, local));
	CHECK_FALSE(engine::scene::LocalAnimationTrack(store, track));
	engine::ecs::Scheduler scheduler;
	engine::scene::RegisterAnimationClockSystem(scheduler);
	engine::scene::RegisterAnimationClockSystem(scheduler);
	scheduler.Add("script-heartbeat", engine::ecs::Phase::Simulation, [track, local](Store &world) {
		for (const Entity each : {track, local}) {
			auto *state = world.GetMutable<AnimationTrack>(each);
			state->Playing = true;
			state->Speed = 2;
		}
	});
	REQUIRE(scheduler.Validate().Status == engine::ecs::SystemScheduleStatus::Ready);
	scheduler.Tick(store, 0.125f);
	CHECK(store.Get<AnimationTrack>(track)->TimePosition == 0.25f);
	const float weight = store.Get<AnimationTrack>(track)->Weight;
	store.SetAdoptOnly(true);
	scheduler.Tick(store, 0.125f);
	// The authority's row keeps what was sent; the client's own track moves on.
	CHECK(store.Get<AnimationTrack>(track)->TimePosition == 0.25f);
	CHECK(store.Get<AnimationTrack>(track)->Weight == weight);
	CHECK(store.Get<AnimationTrack>(local)->TimePosition == 0.5f);
}

namespace {
	using engine::scene::AnimationEvent;
	using engine::scene::AnimationEventKind;

	// An animator with one clip of `length` seconds and the given markers,
	// recorded the way a host records published content.
	struct TimedRig {
		Entity Animator;
		Entity Clip;
	};

	TimedRig MakeTimedRig(
		Store &store, const char *asset, float length, std::vector<engine::scene::ClipMarker> markers
	) {
		TimedRig made;
		made.Animator = store.CreateInstance(AnimatorClass(), "Animator");
		made.Clip = store.CreateInstance(Classes::Find(Name("Animation")), asset);
		store.Set(made.Clip, AnimationClip{Name(asset), {}});
		engine::scene::RecordClipTimeline(store, Name(asset), {length, std::move(markers)});
		return made;
	}

	Entity MakeTrack(Store &store, const TimedRig &rig, bool looped, float speed) {
		const Entity track = store.CreateInstance(Classes::Find(Name("AnimationTrack")), "Track");
		REQUIRE(store.SetParent(track, rig.Animator));
		AnimationTrack state;
		state.Clip = rig.Clip;
		state.Looped = looped;
		store.Set(track, state);
		REQUIRE(engine::scene::PlayAnimationTrack(store, track, 0.0f, 1.0f, speed));
		return track;
	}

	// The (kind, marker, loop) of every event one tick of `delta` reports.
	std::vector<std::tuple<AnimationEventKind, std::string, uint32_t>> Step(Store &store, float delta) {
		store.AdvanceTick(delta);
		(void)engine::scene::AdvanceAnimationTracks(store);
		uint64_t cursor = 0;
		std::vector<std::tuple<AnimationEventKind, std::string, uint32_t>> out;
		for (const AnimationEvent &event : engine::scene::TakeAnimationEvents(store, cursor)) {
			out.emplace_back(event.Kind, std::string(event.Marker.Text()), event.LoopIndex);
		}
		return out;
	}
}

TEST_CASE(
	"the clock reports each marker crossing once, forward, reverse and across loops", "[scene][animation]"
) {
	RegisterSceneClasses();
	Store store("animation_test.markers");
	const TimedRig rig = MakeTimedRig(
		store, "animation_test.markers.walk", 1.0f, {{Name("Left"), 0.25f}, {Name("Right"), 0.75f}}
	);
	const Entity track = MakeTrack(store, rig, true, 1.0f);
	using Kind = AnimationEventKind;

	// Forward within one loop: only Left lies in (0, 0.5].
	CHECK(Step(store, 0.5f) == decltype(Step(store, 0.0f)){{Kind::MarkerReached, "Left", 0}});

	// 2.5 seconds from 0.5 crosses Right, wraps twice and lands on 0.0: each
	// occurrence once, tagged with the loop it belongs to.
	CHECK(
		Step(store, 2.5f) == decltype(Step(store, 0.0f)){
								 {Kind::MarkerReached, "Right", 0},
								 {Kind::DidLoop, "", 1},
								 {Kind::MarkerReached, "Left", 1},
								 {Kind::MarkerReached, "Right", 1},
								 {Kind::DidLoop, "", 2},
								 {Kind::MarkerReached, "Left", 2},
								 {Kind::MarkerReached, "Right", 2},
								 {Kind::DidLoop, "", 3},
							 }
	);
	CHECK(store.Get<AnimationTrack>(track)->TimePosition == 0.0f);
	CHECK(store.Get<AnimationTrack>(track)->LoopCount == 3);

	// Reverse from 0.0 wraps back into the clip and meets Right first.
	store.GetMutable<AnimationTrack>(track)->Speed = -1.0f;
	CHECK(
		Step(store, 0.5f) ==
		decltype(Step(store, 0.0f)){{Kind::DidLoop, "", 4}, {Kind::MarkerReached, "Right", 4}}
	);
	CHECK(store.Get<AnimationTrack>(track)->TimePosition == 0.5f);

	// A seek past both markers reports nothing; travel from there does.
	store.GetMutable<AnimationTrack>(track)->Speed = 1.0f;
	store.GetMutable<AnimationTrack>(track)->TimePosition = 0.9f;
	CHECK(Step(store, 0.0f).empty());
	CHECK(Step(store, 0.2f) == decltype(Step(store, 0.0f)){{Kind::DidLoop, "", 5}});
}

TEST_CASE(
	"an unlooped track stops at its end and a stopped track fades out before Stopped", "[scene][animation]"
) {
	RegisterSceneClasses();
	Store store("animation_test.stopping");
	const TimedRig rig = MakeTimedRig(store, "animation_test.stopping.wave", 1.0f, {{Name("End"), 1.0f}});
	using Kind = AnimationEventKind;

	const Entity once = MakeTrack(store, rig, false, 1.0f);
	CHECK(
		Step(store, 1.5f) ==
		decltype(Step(store, 0.0f)){{Kind::MarkerReached, "End", 0}, {Kind::Stopped, "", 0}}
	);
	CHECK_FALSE(store.Get<AnimationTrack>(once)->Playing);
	CHECK(store.Get<AnimationTrack>(once)->TimePosition == 1.0f);
	CHECK(Step(store, 0.1f).empty());

	const Entity looped = MakeTrack(store, rig, true, 0.0f);
	CHECK(Step(store, 0.1f).empty());
	REQUIRE(engine::scene::StopAnimationTrack(store, looped, 0.2f));
	CHECK(Step(store, 0.1f).empty());
	CHECK(store.Get<AnimationTrack>(looped)->Playing);
	CHECK(Step(store, 0.1f) == decltype(Step(store, 0.0f)){{Kind::Stopped, "", 0}});
	CHECK_FALSE(store.Get<AnimationTrack>(looped)->Playing);

	// A weight adjusted to zero is not a stop.
	REQUIRE(engine::scene::PlayAnimationTrack(store, looped, 0.0f, 0.0f, 0.0f));
	CHECK(Step(store, 0.1f).empty());
	CHECK(store.Get<AnimationTrack>(looped)->Playing);
}

TEST_CASE("tracks in one sync group follow the heaviest track's phase", "[scene][animation]") {
	RegisterSceneClasses();
	Store store("animation_test.sync");
	TimedRig walk = MakeTimedRig(store, "animation_test.sync.walk", 1.0f, {{Name("Step"), 0.5f}});
	const Entity run = store.CreateInstance(Classes::Find(Name("Animation")), "Run");
	store.Set(run, AnimationClip{Name("animation_test.sync.run"), {}});
	engine::scene::RecordClipTimeline(store, Name("animation_test.sync.run"), {2.0f, {{Name("Step"), 1.0f}}});

	const Entity leader = MakeTrack(store, walk, true, 1.0f);
	walk.Clip = run;
	const Entity follower = MakeTrack(store, walk, true, 3.0f);
	store.GetMutable<AnimationTrack>(follower)->WeightTarget = 0.5f;
	REQUIRE(engine::scene::SetAnimationTrackSyncGroup(store, leader, Name("Locomotion")));
	REQUIRE(engine::scene::SetAnimationTrackSyncGroup(store, follower, Name("Locomotion")));

	// The follower's own speed is ignored: it sits at the leader's phase in its
	// own two-second clip, and its marker fires at the matched time.
	(void)Step(store, 0.0f);
	const auto events = Step(store, 0.6f);
	CHECK(store.Get<AnimationTrack>(leader)->TimePosition == 0.6f);
	CHECK(store.Get<AnimationTrack>(follower)->TimePosition == 1.2f);
	CHECK(events.size() == 2);
	CHECK(Step(store, 0.3f).empty());
	CHECK(store.Get<AnimationTrack>(follower)->TimePosition == Catch::Approx(1.8f));
}

// The default `Land` clip puts its footstep at time zero, so the step that
// leaves the start has to report it; a looped clip's wrap reports it after.
TEST_CASE("a marker at a clip's start fires as the track leaves it", "[scene][animation]") {
	RegisterSceneClasses();
	Store store("animation_test.start-marker");
	using Kind = AnimationEventKind;
	const TimedRig land = MakeTimedRig(store, "animation_test.start.land", 0.5f, {{Name("Footstep"), 0.0f}});
	(void)MakeTrack(store, land, false, 1.0f);
	CHECK(Step(store, 0.1f) == decltype(Step(store, 0.0f)){{Kind::MarkerReached, "Footstep", 0}});
	CHECK(Step(store, 0.1f).empty());

	Store looping("animation_test.start-marker.looped");
	const TimedRig walk =
		MakeTimedRig(looping, "animation_test.start.walk", 1.0f, {{Name("Footstep"), 0.0f}});
	(void)MakeTrack(looping, walk, true, 1.0f);
	CHECK(Step(looping, 0.5f) == decltype(Step(looping, 0.0f)){{Kind::MarkerReached, "Footstep", 0}});
	CHECK(
		Step(looping, 0.6f) ==
		decltype(Step(store, 0.0f)){{Kind::DidLoop, "", 1}, {Kind::MarkerReached, "Footstep", 1}}
	);
}

// `Animate` plays the unlooped `Jump` on every jump; a replay after the clip
// ended at full weight must fade in again, not pop.
TEST_CASE("a track replayed after it finished fades in from zero", "[scene][animation]") {
	RegisterSceneClasses();
	Store store("animation_test.replay");
	const TimedRig jump = MakeTimedRig(store, "animation_test.replay.jump", 0.5f, {});
	const Entity track = MakeTrack(store, jump, false, 1.0f);
	(void)Step(store, 1.0f);
	REQUIRE_FALSE(store.Get<AnimationTrack>(track)->Playing);
	REQUIRE(engine::scene::PlayAnimationTrack(store, track, 0.4f, 1.0f, 1.0f));
	(void)Step(store, 0.1f);
	CHECK(store.Get<AnimationTrack>(track)->Weight == Catch::Approx(0.25f));

	// A stopping track played again fades from where it is: a tenth of the
	// way from 0.25 to zero.
	REQUIRE(engine::scene::StopAnimationTrack(store, track, 1.0f));
	(void)Step(store, 0.1f);
	REQUIRE(engine::scene::PlayAnimationTrack(store, track, 1.0f, 1.0f, 1.0f));
	CHECK(store.Get<AnimationTrack>(track)->Weight == Catch::Approx(0.225f));
}

// A fade takes its FadeTime from whatever weight it starts at, so a crossfade
// interrupted half way to a third track keeps the weights summing to one
// instead of sagging toward the bind pose.
TEST_CASE(
	"a fade takes its whole fade time and an interrupted crossfade keeps its total", "[scene][animation]"
) {
	RegisterSceneClasses();
	Store store("animation_test.fade-time");
	TimedRig rig = MakeTimedRig(store, "animation_test.fade.a", 1.0f, {});
	const Entity first = MakeTrack(store, rig, true, 1.0f);
	store.GetMutable<AnimationTrack>(first)->WeightTarget = 0.6f;
	(void)Step(store, 0.1f);
	REQUIRE(store.Get<AnimationTrack>(first)->Weight == Catch::Approx(0.6f));
	REQUIRE(engine::scene::StopAnimationTrack(store, first, 0.5f));
	(void)Step(store, 0.25f);
	CHECK(store.Get<AnimationTrack>(first)->Weight == Catch::Approx(0.3f));
	CHECK(store.Get<AnimationTrack>(first)->Playing);
	(void)Step(store, 0.25f);
	CHECK(store.Get<AnimationTrack>(first)->Weight == 0.0f);
	CHECK_FALSE(store.Get<AnimationTrack>(first)->Playing);

	// A at 0.6 and B at 0.4 when C takes over, all over 0.4 seconds.
	const Entity a = MakeTrack(store, rig, true, 1.0f);
	const Entity b = MakeTrack(store, rig, true, 1.0f);
	const Entity c = MakeTrack(store, rig, true, 1.0f);
	(void)Step(store, 0.1f);
	REQUIRE(engine::scene::AdjustAnimationTrackWeight(store, a, 0.6f, 0.0f));
	REQUIRE(engine::scene::AdjustAnimationTrackWeight(store, b, 0.4f, 0.0f));
	REQUIRE(engine::scene::StopAnimationTrack(store, c, 0.0f));
	(void)Step(store, 0.1f);
	REQUIRE(engine::scene::StopAnimationTrack(store, a, 0.4f));
	REQUIRE(engine::scene::StopAnimationTrack(store, b, 0.4f));
	REQUIRE(engine::scene::PlayAnimationTrack(store, c, 0.4f, 1.0f, 1.0f));
	const auto total = [&] {
		float sum = 0.0f;
		for (const Entity track : {a, b, c})
			sum += store.Get<AnimationTrack>(track)->Weight;
		return sum;
	};
	for (int tick = 0; tick < 4; tick++) {
		(void)Step(store, 0.05f);
		CHECK(total() == Catch::Approx(1.0f).margin(1e-4));
	}
	// Sending the target C is already fading to does not restart its fade.
	REQUIRE(engine::scene::AdjustAnimationTrackWeight(store, c, 1.0f, 0.4f));
	for (int tick = 0; tick < 4; tick++) {
		(void)Step(store, 0.05f);
		CHECK(total() == Catch::Approx(1.0f).margin(1e-4));
	}
	CHECK(store.Get<AnimationTrack>(c)->Weight == 1.0f);
	CHECK_FALSE(store.Get<AnimationTrack>(a)->Playing);
	CHECK_FALSE(store.Get<AnimationTrack>(b)->Playing);
}
