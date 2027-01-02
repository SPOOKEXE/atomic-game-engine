#pragma once

// What is playing on a rig, and what it is playing.
//
// **Four rows rather than one, because they have separate lifetimes.** A
// published clip outlives the world, a procedural buffer belongs to one world,
// an animator belongs to a body, and a track lasts as long as somebody is
// playing it. Combining them would rewrite content whenever playback changes.
//
// **A track is an instance here and a userdata in Roblox, and that is a
// deliberate departure.** Roblox's `AnimationTrack` is opaque because Roblox's
// `Animator` is a black box; `ROADMAP.md` v0.24 says in as many words that this
// engine's is not going to be one - "make humanoid a shim for character
// controller (so not a black box)" and "more modular than roblox standard
// humanoid". A row in the store is what modular means here: it saves, it
// replicates, a script can read it, and a debugger can show it. The cost is that
// playing a clip is `Instance.new` rather than a method call, which is the same
// trade `Sound.Playing` already makes for the same reason.
//
// **Nothing in this module samples clip content.** `scene` is `shared` and holds
// the rows plus their fixed-tick play-head advance, exactly as it holds a
// `Sound` without a mixer. `render::EvaluateAnimations` owns the client-side
// content catalogue, samples clips and writes `Bone::Transform` before the
// palette is collected. The one exception is joint 0's planar root motion,
// which `RootMotion.hpp` samples so the simulation can move the body.
//
// arch-waiver public-header: scene-side API for the animation handler.
// `docs/FUTURE_COMPONENTS.md` says what reads these and in what order. Decision
// 16.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/characters/RootMotion.hpp>
#include <engine/scene/meshes/Skinning.hpp>

#include <bitset>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	class Store;
	class Scheduler;
}

namespace engine::scene {

	// Baked animation bytes owned by a world rather than by an asset catalogue.
	// Scripts build the input records and the script layer bakes them into the
	// same AAN1 format delivered animation assets use. Scene keeps those bytes
	// opaque so it does not gain an upward dependency on assets.
	struct AnimationBuffer {
		// One procedural input record: joint, reserved, time, position, quaternion.
		static constexpr size_t KEYFRAME_BYTES = 36;

		// The existing animation format permits four million 32-byte baked keys.
		static constexpr size_t MAXIMUM_BYTES = 128u * 1024u * 1024u + 2048u;

		// Serialized AAN1 clip bytes, limited by MAXIMUM_BYTES and owned by this world.
		std::vector<std::byte> Data;

		// Bumped whenever Data changes so presentation decodes at most once per edit.
		uint32_t Revision = 0;
	};

	// How a track's channels combine with the ones already playing.
	//
	// Roblox's `AnimationPriority`, and the numbers are its numbers: a saved
	// place and a `.rbxl` import both carry them, and `Enums.hpp`'s `NormalId`
	// records the same decision for the same reason.
	//
	// @since v0.19
	enum class AnimationPriority : uint8_t {
		// Anything with nothing better to do. A breathing idle.
		Core = 0,

		// Walking, running, swimming.
		Idle = 1,

		// A deliberate movement, which beats locomotion.
		Movement = 2,

		// A one-off the game asked for, which beats everything below it.
		Action = 3,

		// Reserved above `Action` for a game that needs a layer of its own,
		// which is Roblox's `Action2` through `Action4` collapsed into one: four
		// numbered layers with no meaning between them is a set nobody can name,
		// and this engine has no content that uses more than one.
		Override = 4,
	};

	// How a track's sample reaches the pose.
	//
	// @since v0.26
	enum class AnimationBlendMode : uint8_t {
		// Blended with the other tracks of its priority, the layers lerped in
		// priority order.
		Override = 0,

		// The clip's change from its first keyframe, applied on top of the
		// blended override result and scaled by the track's weight.
		Additive = 1,
	};

	// What an `Animation` instance holds.
	//
	// **Two names plus an optional buffer, and the rig name makes a mismatch refusable.** A clip is
	// authored against one rig: its channels name joint slots, and those slots
	// mean nothing on a different skeleton. Without `Rig` the failure is a
	// character folding itself inside out with nothing in the file to explain it;
	// with it, the handler refuses at the point the track is created.
	//
	// @since v0.19
	struct AnimationClip {
		// Which clip. Roblox's `AnimationId`, and a `core::Name` for rule 4's
		// reason: it crosses a save file, a wire and a manifest.
		core::Name Asset;

		// Which `Skeleton::Rig` this clip's channels were authored against. An
		// invalid name means the author has not said, which plays anywhere.
		core::Name Rig;

		// A world-owned clip. When present it takes precedence over Asset, allowing
		// an Animation to switch from published content to procedurally baked data
		// without giving AnimationTrack a second reference path.
		ecs::Entity Buffer = ecs::NULL_ENTITY;
	};

	// Replaces one AnimationBuffer's canonical bytes and advances its revision.
	// The byte format remains opaque at this layer.
	bool SetAnimationBuffer(ecs::Store &store, ecs::Entity instance, std::span<const std::byte> bytes);

	// What drives a rig's pose, on an `Animator` instance.
	//
	// **Roblox puts it under a `Humanoid` and this one may sit anywhere**, which
	// is the modularity the roadmap asks for: an animator over a door hinge, a
	// flag or a crane arm is the same machinery, and requiring a humanoid to
	// reach it would be requiring a health bar to open a door.
	//
	// @since v0.19
	struct Animator {
		// The entity carrying the `Skeleton` this poses, or a null entity for the
		// nearest rig at or above its own parent.
		//
		// **A handle rather than a search every frame**, and null rather than a
		// second component to mean "the obvious one": the obvious one is what an
		// author gets by parenting the animator into the model, and a handle is
		// what a game with two rigs on one model needs.
		//
		// **Widest first**, so the object representation a snapshot writes holds
		// no padding between this and the fields below it.
		ecs::Entity Rig;

		// How much of a clip's root channel is turned into movement of the rig
		// itself rather than of its root joint, 0 to 1.
		//
		// Roblox's `Animator.RootMotionWeight`. Zero is animation in place, which
		// is what a character driven by a controller wants; one is animation that
		// drives the body, which is what a cutscene wants. The same fraction is
		// taken out of the root joint's pose, so the rig ends up where the clip
		// put it. See `RootMotion.hpp`.
		float RootMotionWeight = 0.0f;

		// Whether the root channel moves the rig at all.
		//
		// Separate from the weight so a game that switches root motion off and
		// back on keeps whatever blend it had chosen, where a weight driven to
		// zero has lost it.
		bool RootMotion = false;

		// Whether the pose may be evaluated less often than once a tick when
		// nobody is close enough to see it.
		//
		// Roblox's `EvaluationThrottled`. Stored rather than decided by the
		// handler, because it is a per-rig authoring decision: a boss animation
		// that stutters at distance is a bug and a background crowd that does not
		// is a waste.
		bool EvaluationThrottled = true;

		// Explicit padding, for the reason `Components.hpp` opens with.
		uint8_t Reserved[2] = {};
	};

	// One clip being played on one animator, on an `AnimationTrack` instance.
	//
	// **The play head is stored and the pose is not.** What a track holds is
	// where in the clip it is and how loudly it is speaking; what that produces
	// is `Bone::Transform`, which is a different row and is derived. Storing a
	// sampled pose here would be the second copy of a derived fact this module
	// refuses everywhere else.
	//
	// @since v0.19
	struct AnimationTrack {
		// The `Animation` instance carrying the clip this plays, or a null entity
		// for a track nothing has been loaded into yet.
		ecs::Entity Clip;

		// How far into the clip the play head is, in seconds.
		//
		// **Seconds and not a fraction**, because a track's speed changes and a
		// fraction of an unknown length is not a position anybody can reason
		// about. `Length` is the clip's and is not stored here for that reason:
		// it is a fact about content, exactly as a mesh's triangle count is, and
		// `MeshCatalogue`'s argument applies unchanged.
		float TimePosition = 0.0f;

		// How fast the play head advances, as a multiple of real time. Negative
		// plays backwards.
		float Speed = 1.0f;

		// How much of this track reaches the pose right now, 0 to 1.
		float Weight = 0.0f;

		// What `Weight` is moving towards.
		//
		// **Two fields, because a fade is the ordinary way a track starts and
		// stops.** Collapsing them would make every fade a script's job and every
		// game's fade slightly different.
		float WeightTarget = 1.0f;

		// How long the current fade takes, in seconds, whatever weight it
		// started from. Zero snaps.
		float FadeTime = 0.1f;

		// Seconds left in the current fade. The clock moves `Weight` the rest
		// of the way to `WeightTarget` over them, so an interrupted crossfade
		// stays linear. Zero while `Weight` is away from its target starts a
		// fade of `FadeTime`, which is how a target written straight to the
		// row fades.
		float FadeRemaining = 0.0f;

		// How many times the play head has wrapped since the track last
		// started. Marker events carry it as their loop index.
		uint32_t LoopCount = 0;

		// Which layer this track's channels land on.
		AnimationPriority Priority = AnimationPriority::Core;

		// Whether the play head wraps at the end of the clip.
		bool Looped = false;

		// Whether the play head is advancing at all.
		//
		// **A flag rather than the track's existence**, which is `Sound.Playing`'s
		// arrangement and is here for its reason: a game that stops a track and
		// starts it again wants the same row back, and destroying and recreating
		// an instance per stop is a structural change per stop on the wire.
		bool Playing = false;

		// Whether the sample replaces or adds to the pose.
		AnimationBlendMode BlendMode = AnimationBlendMode::Override;

		// Set by `StopAnimationTrack`: the clock clears `Playing` and reports
		// `Stopped` once the weight has faded to zero. A weight driven to zero
		// by `AdjustWeight` keeps playing.
		bool Stopping = false;

		// Whether the clip's travel over the ground is left out of the pose
		// without moving the body, because something else already moves it.
		// `Animator.RootMotion` is the other answer: it hands the travel to
		// the body.
		bool InPlace = false;

		// Whether this track's fades are inertialised. The weight then lands
		// at once and `TransitionSerial` moves, and the evaluator carries the
		// old pose's difference and speed out over the fade time. One pose is
		// sampled through the change instead of two.
		bool Inertial = false;

		// Moves by one, wrapping, each time the track asks for a transition.
		uint8_t TransitionSerial = 0;

		// How long that transition lasts, in hundredths of a second.
		uint8_t TransitionHundredths = 0;

		// Explicit padding, for the reason `Components.hpp` opens with.
		uint8_t Reserved[3] = {};
	};

	// Which bones a track reaches and which tracks it keeps time with, on an
	// `AnimationTrack` that has either. Absent means the whole rig and no group.
	//
	// **A second row rather than more `AnimationTrack` fields**, because both
	// hold names: the track row stays trivially copyable for the clock and the
	// sampler, and only the tracks that use a mask or a group pay for this one.
	//
	// @since v0.26
	struct AnimationTrackLayer {
		// Bones a mask may list.
		static constexpr size_t MAXIMUM_MASK_BONES = MAX_JOINTS;

		// Tracks under one animator with the same group share a normalised
		// phase. Invalid means none.
		core::Name SyncGroup;

		// `Bone` instance names the track reaches. Empty means every bone.
		std::vector<core::Name> Mask;

		// Whether a listed bone also brings every bone below it.
		bool MaskDescendants = false;

		// Bumped whenever `Mask` or `MaskDescendants` changes, so a compiled
		// mask is rebuilt at most once per edit.
		uint32_t MaskRevision = 0;
	};

	// Joints a mask reaches, one bit per `Bone::Joint`.
	using AnimationJointMask = std::bitset<MAX_JOINTS>;

	// Compiles bone names against a rig's `Bone` instances.
	//
	// @param store       The world.
	// @param rig         The entity carrying the `Skeleton`.
	// @param bones       Bone instance names.
	// @param descendants Whether a listed bone brings its descendants.
	// @param missing     Set to the first name no bone under the rig carries.
	// @return The joints reached, or nothing when a name is missing.
	std::optional<AnimationJointMask> CompileAnimationMask(
		const ecs::Store &store,
		ecs::Entity rig,
		std::span<const core::Name> bones,
		bool descendants,
		core::Name *missing = nullptr
	);

	// Replaces a track's mask and bumps its revision, adding the layer row when
	// absent. An empty list clears the mask.
	// @return `false` when the entity is not a track or the list is too long.
	bool SetAnimationTrackMask(
		ecs::Store &store, ecs::Entity track, std::span<const core::Name> bones, bool descendants
	);

	// Sets or clears a track's sync group, adding the layer row when absent.
	// @return `false` when the entity is not a track.
	bool SetAnimationTrackSyncGroup(ecs::Store &store, ecs::Entity track, core::Name group);

	// Starts or retargets a track the way Roblox's `AnimationTrack:Play` does.
	// A track that was not playing, or was stopping, restarts at time zero with
	// its loop count cleared; a playing one keeps its time. A track that was
	// not playing fades in from weight zero, a stopping one from its weight,
	// and a playing one asked for the weight it is fading to keeps that fade.
	// @return `false` when the entity is not a track.
	bool PlayAnimationTrack(ecs::Store &store, ecs::Entity track, float fadeTime, float weight, float speed);

	// Fades a playing track out over `fadeTime`; the clock stops it at zero.
	// @return `false` when the entity is not a track.
	bool StopAnimationTrack(ecs::Store &store, ecs::Entity track, float fadeTime);

	// Fades a track's weight to `weight` over `fadeTime`, as Roblox's
	// `AnimationTrack:AdjustWeight` does, without starting or stopping it. The
	// target a fade is already heading for keeps its progress, so a blend
	// sending the same weight every tick does not restart its fade.
	// @return `false` when the entity is not a track.
	bool AdjustAnimationTrackWeight(ecs::Store &store, ecs::Entity track, float weight, float fadeTime);

	// Asks the evaluator to carry the pose drawn now into whatever this track
	// plays next over `seconds`, at most 2.55. Changes the row only; the caller
	// stores it.
	void RequestTransition(AnimationTrack &track, float seconds);

	// Whether a track is this client's own: a predicted, client-local row that
	// a script on this machine loaded (`LoadAnimation` on a replica makes
	// one). A replica's clock advances only these, and the sampler lets one
	// shadow the authority's track of the same clip on the same animator.
	bool LocalAnimationTrack(const ecs::Store &store, ecs::Entity track);

	// The animator a track belongs to: the nearest `Animator` at or above its
	// parent, or a null entity.
	ecs::Entity AnimatorOfTrack(const ecs::Store &store, ecs::Entity track);

	// The clip's timeline for an `Animation` instance, or null while its
	// content is unknown to this world. See `RootMotionClips`.
	const ClipTimeline *ClipTimelineOf(const ecs::Store &store, ecs::Entity clip);

	// What the clock reported about one track this tick.
	enum class AnimationEventKind : uint8_t {
		// The play head crossed a marker.
		MarkerReached,
		// The play head wrapped.
		DidLoop,
		// The track finished, or faded to zero after a stop.
		Stopped,
	};

	// One clock report, in the order the tick produced it.
	struct AnimationEvent {
		// Increases by one per event over the life of the world.
		uint64_t Sequence = 0;
		ecs::Entity Track = ecs::NULL_ENTITY;
		AnimationEventKind Kind = AnimationEventKind::MarkerReached;
		// The marker's name, for `MarkerReached`.
		core::Name Marker;
		// The loop the marker occurrence belongs to, or the loop just entered.
		uint32_t LoopIndex = 0;
	};

	// The last clock tick's reports, as a world resource. Rebuilt each tick and
	// never saved. Runtimes read it with a cursor after the mutation barrier, so
	// each runtime sees every event once.
	struct AnimationEvents {
		// Events kept per tick; later ones are counted in `Dropped`.
		static constexpr size_t MAXIMUM_PER_TICK = 4096;

		std::vector<AnimationEvent> Log;
		uint64_t NextSequence = 1;
		uint64_t Dropped = 0;
	};

	// The events with a sequence at or after `cursor`, which then moves past
	// the newest.
	std::vector<AnimationEvent> TakeAnimationEvents(const ecs::Store &store, uint64_t &cursor);

	// The animator that should pose a rig, resolved from the tree.
	//
	// **A function rather than a handle on the `Skeleton`**, because the tree
	// already says it: an animator names its rig or sits inside the model that
	// holds one, and a back-pointer would be the second copy that goes stale the
	// first time somebody reparents one.
	//
	// **Searches the rig's own subtree and its parent's, and never the world.**
	// Roblox's arrangement is an `Animator` under a `Humanoid` under the
	// character `Model`, with the skinned mesh a sibling of that humanoid, so
	// those two subtrees cover every rig anybody authors. An animator further
	// away is reached from its own side through `Animator::Rig`, which is what
	// the handle is for; scanning every animator in the world to answer that case
	// would cost a walk of the world per call.
	//
	// @param store The world.
	// @param rig   The entity carrying the `Skeleton`.
	// @return The animator posing it, or a null entity when nothing does.
	ecs::Entity AnimatorFor(const ecs::Store &store, ecs::Entity rig);

	// The rig an animator poses.
	//
	// `Animator::Rig` when it names one, and otherwise the nearest `Skeleton` at
	// or above the animator's parent - which is what parenting an animator into a
	// character model means.
	//
	// @param store    The world.
	// @param animator The animator instance.
	// @return The rig's entity, or a null entity when it reaches none.
	ecs::Entity RigFor(const ecs::Store &store, ecs::Entity animator);

	// Whether a clip may be played on a rig.
	//
	// **The one refusal this module makes about animation**, and it is here
	// rather than in the handler because both the handler and an editor's
	// "preview this clip" need the same answer, and two statements of it would
	// disagree about the permissive case.
	//
	// A clip that names no rig plays on anything, which is what an author gets
	// before anybody has said otherwise.
	//
	// @param clip     The clip.
	// @param skeleton The rig it would be played on.
	// @return `true` when the clip was authored for that rig or for none.
	bool ClipFitsRig(const AnimationClip &clip, const Skeleton &skeleton);

	// Advances playing track heads and fade weights by the world's fixed tick,
	// and rebuilds `AnimationEvents`. An adopt-only store (a replica) advances
	// only its `LocalAnimationTrack`s: the authority's rows keep the heads and
	// weights it sent, and report nothing here.
	//
	// A track whose clip timeline is known wraps or ends here: a looped head
	// stays within [0, Length) and counts each wrap, an unlooped one stops at
	// either end. Every marker occurrence the head crosses this tick is
	// reported once, forward or reverse and across several wraps (a marker at
	// time zero when the head first leaves the clip's start), and a write
	// to `TimePosition` between ticks moves the head without reporting what it
	// skipped. Tracks sharing a sync group under one animator follow the
	// playing track with the highest weight (ties to the lower entity), taking
	// its normalised phase: a follower is placed at the leader's phase
	// silently and reports only what the leader's step crossed, so joining a
	// group or a change of leader reports nothing. A track whose clip content
	// is unknown advances without wrapping, as the sampler wraps it.
	// @return The number of track rows changed.
	size_t AdvanceAnimationTracks(ecs::Store &store);

	// Where a track's head travels in one clock step, in unwrapped clip seconds.
	struct AnimationTrackStep {
		float From = 0.0f;
		float To = 0.0f;
	};

	// The step `AdvanceAnimationTracks` will take this track through over
	// `delta` seconds: from its stored head placed inside the clip, at its own
	// speed, or for a sync group follower from the leader's phase before the
	// step to its phase after it. Root motion reads it so a follower moves the
	// body as far as its clip actually travels. A track that is not playing
	// stays put; a negative or non-finite delta is zero.
	AnimationTrackStep PlannedAnimationTrackStep(const ecs::Store &store, ecs::Entity track, float delta);

	// One track's play head and fade weight moved on by `delta` seconds, which
	// `AdvanceAnimationTracks` applies to every row. A negative or non-finite
	// delta advances nothing.
	// @return The advanced track.
	AnimationTrack AdvancedAnimationTrack(const AnimationTrack &track, float delta);

	// An editor's preview of tracks in a world that does not tick, and the pose
	// it produces, held as a store resource and never as rows.
	//
	// **A resource, because nothing may save, replicate or observe it.** Preview
	// time is the editor's picture of a clip, not something the author wrote. The
	// stored `AnimationTrack` and `Bone` rows keep their authored values, so a
	// save, a Play snapshot, an undo step or a `Changed` listener never sees the
	// preview. Studio installs it only for the length of one presentation.
	//
	// An animator with a track listed in `Tracks` is previewed:
	// `render::EvaluateAnimations` writes its rig's pose into `Poses` instead of
	// `Bone::Transform`, `ResolveBones` composes that rig a second time into
	// `WorldFrames`, and the skin palette reads `WorldFrames` first.
	struct AnimationPreview {
		// The previewed state of each listed `AnimationTrack` instance.
		std::unordered_map<ecs::Entity, AnimationTrack> Tracks;

		// The previewed `Bone::Transform` of each bone under a previewed rig.
		std::unordered_map<ecs::Entity, core::CFrame> Poses;

		// The previewed `Bone::WorldFrame` of each of those bones.
		std::unordered_map<ecs::Entity, core::CFrame> WorldFrames;
	};

	// The bones scripts posed over the animation this tick, as a store resource.
	//
	// Roblox's rule for `Transform`: an `Animator` writes it first, a script may
	// then write over it, and the script's pose is the one drawn. Animation is
	// sampled here after scripts run, so a script's write is kept in the row and
	// the animated pose it covers is kept beside it. A script that blends from the
	// pose it reads therefore starts from the animation and not from its own last
	// answer.
	//
	// `render::EvaluateAnimations` installs it, so a world that draws nothing
	// tracks nothing. A write lasts until the tick after it, unless repeated.
	struct ScriptedPoses {
		// What one scripted bone needs to give way to its animation again.
		struct Pose {
			// What the animation says, once `Evaluated`.
			core::CFrame Animated;

			// The tick the first evaluation after the write saw.
			uint64_t Tick = 0;

			// Whether the animation has been evaluated since the write.
			bool Evaluated = false;

			// Whether a render step wrote it, so its skin is drawn as it is and not
			// on its way from the last tick. See `PlacingForPicture`.
			bool ForPicture = false;
		};

		std::unordered_map<ecs::Entity, Pose> Bones;
	};

	// Installs fixed-tick semantic playback once, after scripts when present.
	// Adopt-only stores retain the authority's received track time and fade
	// weights and advance only their own local tracks.
	void RegisterAnimationClockSystem(ecs::Scheduler &scheduler);

	// The `Animator` class id, registering the scene tree on first call.
	//
	// @return The class id.
	ecs::ClassId AnimatorClass();
}
