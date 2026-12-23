#pragma once

// Motion matching: a track that chooses its own clip and time.
//
// A `MotionDatabase` instance holds a baked pose library and, as children, the
// `Animation` instances its clips are named after. A `MotionMatcher` is an
// `AnimationTrack` with a second row: it plays, stops, blends, masks and
// replicates as any track does, and while it plays, `game::MatchMotion` writes
// which clip and where. Nothing else about playback knows it is there.
//
// The library's bytes stay opaque at this layer, as `AnimationBuffer`'s do.
//
// @tier L7 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::scene {

	// The baked library on a `MotionDatabase` instance. The authority searches
	// it and never sends it: a client is told the clip and time that won.
	struct MotionDatabase {
		static constexpr size_t MAXIMUM_BYTES = 256u * 1024u * 1024u;

		// `assets::PoseDatabase` bytes.
		std::vector<std::byte> Data;
		// Bumped whenever `Data` changes, so a search decodes once per edit.
		uint32_t Revision = 0;
	};

	// The searching half of a `MotionMatcher`.
	struct MotionMatcher {
		// The `MotionDatabase` searched.
		ecs::Entity Database = ecs::NULL_ENTITY;

		// Where to go and what to face, in the world, for a rig with no
		// character round it or with `FollowCharacter` off. Metres a second; a
		// zero facing keeps the rig's own.
		core::Vector3 DesiredVelocity;
		core::Vector3 DesiredFacing;

		// Seconds between searches. A clip running out searches at once.
		float SearchInterval = 0.1f;
		// Seconds a change of clip is carried over.
		float TransitionTime = 0.25f;
		// Seconds for the planned path to cover half of a change of direction
		// or speed. Longer commits to the current movement for longer.
		float Responsiveness = 0.12f;
		// How much cheaper, as a share, another frame must be than carrying on.
		float ChangeThreshold = 0.1f;

		// Read the desired movement from the character the rig belongs to: its
		// humanoid's move direction and walk speed, and the facing its intent
		// asks for.
		bool FollowCharacter = true;
		uint8_t Reserved[7] = {};
	};

	// What the search is doing, for the machine doing it. Never saved or sent.
	struct MotionMatcherState {
		// The movement and facing the planned path starts from.
		core::Vector3 Velocity;
		core::Vector3 Acceleration;
		core::Vector3 Facing;
		// Seconds until the next search.
		float Countdown = 0.0f;
		// Seconds the body has gone nowhere while asked to move.
		float Stalled = 0.0f;
		// What the last choice cost, squared weighted distance.
		float Cost = 0.0f;
		// Rows the last search measured.
		uint32_t Compared = 0;
		uint32_t Searches = 0;
		// Changes of clip or time so far.
		uint32_t Jumps = 0;
		// The library frame playing, or its `PoseMatch::NONE`.
		uint32_t Frame = 0xFFFFFFFFu;
		uint32_t DatabaseRevision = 0;
	};

	// Replaces a library's bytes and moves its revision.
	// @return `false` when the entity is not a `MotionDatabase` or there are
	//         too many bytes.
	bool SetMotionDatabase(ecs::Store &store, ecs::Entity instance, std::span<const std::byte> bytes);

	void RegisterMotionMatchingComponents();
	void RegisterMotionMatchingClasses(ecs::ClassId instance, ecs::ClassId track);
}
