#pragma once

// Applies `Animator` root motion on the simulation side.
//
// Every tick, before the character controller and the track clock, this takes
// each root-motion animator's playing tracks, works out how far joint 0's
// planar channel moves over the advance the clock is about to make, and hands
// that movement (times `RootMotionWeight`) to the body: as a velocity through
// the humanoid controller when the rig belongs to a character with a live
// humanoid, otherwise as a rigid move of the rig's model and everything under
// it. The authority runs it, so the result replicates like any other movement.
//
// `scene/characters/RootMotion.hpp` has the curve and the planar math.
//
// @tier L12 · shared

#include <engine/scene/characters/RootMotion.hpp>

#include <cstddef>
#include <optional>

namespace engine::assets {
	struct AnimationData;
	class ChunkStore;
	class Manifest;
}

namespace engine::ecs {
	class Scheduler;
	class Store;
}

namespace engine::game {

	// Joint 0's channel of a clip, or nothing when the clip has none.
	std::optional<scene::RootMotionCurve> RootMotionCurveFrom(const assets::AnimationData &clip);

	// Records every animation in a content store's manifest into `into`.
	//
	// @return How many clips carried a root channel.
	size_t AddRootMotionClipsFrom(
		scene::RootMotionClips &into, const assets::ChunkStore &chunks, const assets::Manifest &manifest
	);

	// Copies a host's published curves onto a world, keeping its buffered ones.
	void MergeRootMotionClips(ecs::Store &store, const scene::RootMotionClips &clips);

	// Rebuilds `scene::RootMotionDrives` and moves non-character models for this
	// tick, from the track times `scene::AdvancedAnimationTrack` will produce.
	//
	// @return How many animators produced movement.
	size_t ApplyRootMotion(ecs::Store &store);

	// Registers "animation.root-motion" in PreSimulation, before the character
	// controller when it is present. Skipped in an adopt-only store.
	void RegisterRootMotionSystem(ecs::Scheduler &scheduler);
}
