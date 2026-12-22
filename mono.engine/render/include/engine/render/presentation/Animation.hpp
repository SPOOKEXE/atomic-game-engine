#pragma once

// Device-neutral animation clip residency and pose evaluation.
// @tier L12 · client

#include <engine/assets/Animation.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/characters/Animation.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>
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
			std::optional<assets::AnimationData> Clip;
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
		std::unordered_map<uint32_t, assets::AnimationData> Clips;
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
		// Members by animator, valid while the store, its layout and its parent
		// column all repeat. Local and never saved.
		std::unordered_map<ecs::Entity, AnimatorMembers> Members;
		uint64_t MembersStore = 0;
		uint64_t MembersLayout = 0;
		uint64_t MembersParents = 0;
	};

	// Registers decoded clip data under a stable animation name, and its joint 0
	// channel as the world's `scene::RootMotionClips` entry for that name.
	bool RecordAnimation(ecs::Store &store, const core::Name &name, const assets::AnimationData &clip);
	// Finds a registered clip by name, or null when absent.
	const assets::AnimationData *FindAnimation(const ecs::Store &store, const core::Name &name);

	// Samples due rigs at current track time and retains bones between evaluations.
	// An animator with `RootMotion` on has `RootMotionWeight` of joint 0's planar
	// movement removed, since the simulation moved the body by it. A masked
	// track reaches only its mask's joints. Additive tracks apply their clip's
	// change from its first keyframe on top of the blended override layers.
	// A track listed in a `scene::AnimationPreview` resource is sampled from there.
	// A `scene::LocalAnimationTrack` hides every other track of its clip under
	// the same animator, so a predicting client draws its own locomotion
	// rather than the authority's copy of it.
	// Returns the number of Bone rows whose Transform changed.
	size_t EvaluateAnimations(ecs::Store &store);

	// Installs visual sampling and bone resolution once, in that order before collection.
	// Does not advance semantic track time, including in a replicated world.
	void RegisterAnimationPresentationSystems(ecs::Scheduler &scheduler);
}
