#pragma once

// Device-neutral animation clip residency and pose evaluation.
// @tier L12 · client

#include <engine/assets/Animation.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>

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

		// Decoded clips indexed by interned animation name.
		std::unordered_map<uint32_t, assets::AnimationData> Clips;
		// Per-entity clip load state while content arrives.
		std::unordered_map<ecs::Entity, BufferedClip> Buffers;
	};

	// Registers decoded clip data under a stable animation name, and its joint 0
	// channel as the world's `scene::RootMotionClips` entry for that name.
	bool RecordAnimation(ecs::Store &store, const core::Name &name, const assets::AnimationData &clip);
	// Finds a registered clip by name, or null when absent.
	const assets::AnimationData *FindAnimation(const ecs::Store &store, const core::Name &name);

	// Samples due rigs at current track time and retains bones between evaluations.
	// An animator with `RootMotion` on has `RootMotionWeight` of joint 0's planar
	// movement removed, since the simulation moved the body by it.
	// A track listed in a `scene::AnimationPreview` resource is sampled from there.
	// Returns the number of Bone rows whose Transform changed.
	size_t EvaluateAnimations(ecs::Store &store);

	// Installs visual sampling and bone resolution once, in that order before collection.
	// Does not advance semantic track time, including in a replicated world.
	void RegisterAnimationPresentationSystems(ecs::Scheduler &scheduler);
}
