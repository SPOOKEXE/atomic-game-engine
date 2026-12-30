#pragma once

// Device-neutral animation clip residency and pose evaluation.
// @tier L12 · client

#include <engine/assets/Animation.hpp>
#include <engine/assets/CompressedAnimation.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/AnimatorSamples.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::ecs {
	class Store;
	class Scheduler;
}

namespace engine::render {
	// Clip data indexed for animation playback in one world.
	struct AnimationCatalogue {
		// A streamed clip and the revision last seen by the renderer.
		struct BufferedClip {
			// Source revision used to avoid reloading an unchanged clip.
			uint32_t Revision = 0;
			// Whether this entry has completed a load attempt.
			bool Loaded = false;
			// Decoded clip, absent when the source was unavailable.
			std::optional<assets::PlayableClip> Clip;
		};

		// A track's mask compiled against the rig it last posed.
		struct CompiledMask {
			// `AnimationTrackLayer::MaskRevision` it was compiled from.
			uint32_t Revision = 0;
			// The rig it was compiled against.
			ecs::Entity Rig;
			// Joints the track reaches. Empty when a name no longer resolves.
			scene::AnimationJointMask Joints;
		};

		// Decoded clips indexed by interned animation name.
		std::unordered_map<uint32_t, assets::PlayableClip> Clips;
		// Per-entity clip load state while content arrives.
		std::unordered_map<ecs::Entity, BufferedClip> Buffers;
		// Compiled masks by track entity. Local and never saved.
		std::unordered_map<ecs::Entity, CompiledMask> Masks;

		// What evaluation reads under one animator, in walk order: its tracks
		// and its rig's bones. Values are read fresh each frame; only who is
		// where is kept, so the two descendant walks run once per layout.
		struct AnimatorMembers {
			// The rig the bones were gathered under.
			ecs::Entity Rig;
			// Descendants of the animator with an `AnimationTrack`.
			std::vector<ecs::Entity> Tracks;
			// Descendants of the rig with a `Bone`.
			std::vector<ecs::Entity> Bones;
		};
		// Members by animator, valid while the store, its count of tracks and
		// bones that came and went, and its parent column all repeat. Local and never saved.
		std::unordered_map<ecs::Entity, AnimatorMembers> Members;
		uint64_t MembersStore = 0;
		uint64_t MembersLayout = 0;
		uint64_t MembersParents = 0;

		// The last two poses drawn for an animator with inertialised tracks, and
		// the difference being carried out since the last change.
		struct InertialPose {
			// How far a bone was from the pose that replaced its own, and how
			// fast that was changing: a move and a turn as an axis times an angle.
			struct Offset {
				core::Vector3 Move, MoveRate, Turn, TurnRate;
			};
			// The bones the poses are of, in walk order.
			std::vector<ecs::Entity> Bones;
			// `AnimationTrack::TransitionSerial` of each track last frame.
			std::vector<std::pair<ecs::Entity, uint8_t>> Serials;
			// The poses drawn at `LatestAt` and, before it, `EarlierAt`.
			std::vector<core::CFrame> Latest, Earlier;
			double LatestAt = 0.0, EarlierAt = 0.0;
			// Poses held: 0, 1 or 2.
			uint32_t Held = 0;
			std::vector<Offset> Offsets;
			// How far a clip curve was from the one that replaced it.
			struct CurveOffset {
				core::Name Name;
				float Value = 0.0f, Weight = 0.0f;
			};
			// The curves as last given out, and what is being carried out of them.
			std::vector<scene::AnimatorCurve> Curves;
			std::vector<CurveOffset> CurveOffsets;
			double Started = 0.0;
			float Duration = 0.0f;
		};
		// By animator. Local and never saved.
		std::unordered_map<ecs::Entity, InertialPose> Inertial;

		// Counts every change to `Clips`, `Buffers` or `Masks` that could make a
		// kept pointer into them mean something else.
		uint64_t Revision = 0;

		// The last pose an animator's tracks gave and everything it was made
		// from. Track time moves by the tick, so the frames drawn between two
		// ticks all ask for the same pose.
		struct KeptPose {
			// One playing track, as far as the pose depends on it.
			struct Track {
				ecs::Entity Entity;
				const assets::PlayableClip *Clip = nullptr;
				const scene::AnimationJointMask *Mask = nullptr;
				float TimePosition = 0.0f, Weight = 0.0f, Speed = 0.0f;
				scene::AnimationPriority Priority{};
				scene::AnimationBlendMode BlendMode{};
				bool Looped = false, InPlace = false;

				bool operator==(const Track &) const = default;
			};
			// What fading by inertia reads of a track, playing or not.
			struct Transition {
				ecs::Entity Entity;
				uint8_t Serial = 0;
				bool Inertial = false;

				bool operator==(const Transition &) const = default;
			};
			// Everything the pose is a function of.
			struct Source {
				uint64_t Revision = 0;
				float RootMotion = 0.0f, PoseScale = 1.0f;
				// The clock when a track fades by inertia, or zero.
				double Elapsed = 0.0;
				std::vector<Track> Tracks;
				std::vector<Transition> Transitions;
				std::vector<std::pair<ecs::Entity, uint16_t>> Bones;

				bool operator==(const Source &) const = default;
			};
			Source From;
			// One frame for each of `From.Bones`.
			std::vector<core::CFrame> Posed;
		};
		// By animator. Local and never saved.
		std::unordered_map<ecs::Entity, KeptPose> Kept;
	};

	// Registers decoded clip data under a stable animation name, and its joint 0
	// channel as the world's `scene::RootMotionClips` entry for that name.
	bool RecordAnimation(ecs::Store &store, const core::Name &name, const assets::AnimationData &clip);
	// The same for a clip in either form. A compressed one stays compressed.
	bool RecordAnimation(ecs::Store &store, const core::Name &name, assets::PlayableClip clip);
	// Finds a registered clip by name, or null when absent.
	const assets::PlayableClip *FindAnimation(const ecs::Store &store, const core::Name &name);

	// Samples due rigs at current track time and retains bones between evaluations.
	// An animator with `RootMotion` on has `RootMotionWeight` of joint 0's planar
	// movement removed, since the simulation moved the body by it. A masked
	// track reaches only its mask's joints. Additive tracks apply their clip's
	// change from its first keyframe on top of the blended override layers.
	// A track listed in a `scene::AnimationPreview` resource is sampled from there.
	// A `scene::LocalAnimationTrack` hides every other track of its clip under
	// the same animator, so a predicting client draws its own locomotion
	// rather than the authority's copy of it.
	// An animator asked again with nothing moved, as on every frame between two
	// ticks, is given its kept pose and samples no clip.
	// Returns the number of Bone rows whose Transform changed.
	size_t EvaluateAnimations(ecs::Store &store);

	// Installs visual sampling and bone resolution once, in that order before collection.
	// Does not advance semantic track time, including in a replicated world.
	void RegisterAnimationPresentationSystems(ecs::Scheduler &scheduler);
}
