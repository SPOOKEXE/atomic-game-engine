#pragma once

// What Studio reads about character simulation tiers, the physics joint cap
// and a character's animation tracks.
//
// Also what sits beside those tracks: motion matching, held feet, faces and
// morph targets.
//
// Pure reads of one store, so the panels that draw them (Properties,
// Statistics, Explorer and the viewport's "Character Tiers" labels) and the
// headless tests ask the same questions. Nothing here is cached by a panel.
//
// **Tier rows live on the authority.** `CharacterFidelity` is never
// replicated, and a Play replica keeps the authority's entity ids, so a panel
// showing a replica reads the rows from `Editor::VisualWorldOf` of it and
// looks them up by the same handle. Two separate `Universe::Enter` calls,
// never nested.

#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Faces.hpp>
#include <engine/scene/characters/Fidelity.hpp>
#include <engine/scene/characters/MotionMatching.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace studio {

	// One humanoid's tier row.
	struct CharacterTierEntry {
		engine::ecs::Entity Humanoid;
		engine::scene::CharacterFidelity Row;
	};

	// Every tier row in `store`, sorted by entity id for `FindCharacterTier`.
	// Empty on a replica: rows exist only where `character.tier` runs.
	//
	// The iterating reads take a mutable store because `Store::Each` and
	// `Store::Query` do; none of them writes.
	std::vector<CharacterTierEntry> CharacterTiers(engine::ecs::Store &store);

	// The row for `humanoid` in `tiers`, or null.
	const engine::scene::CharacterFidelity *
	FindCharacterTier(std::span<const CharacterTierEntry> tiers, engine::ecs::Entity humanoid);

	// The colour a tier is drawn in, packed as imgui's `IM_COL32` (ABGR):
	// green, yellow, orange, grey from Full to Dormant.
	uint32_t TierColour(engine::scene::SimulationTier tier);

	// How many humanoids sit in each tier, and how many have no row yet.
	struct CharacterTierCounts {
		uint32_t Tiers[4] = {};
		uint32_t Untiered = 0;
	};

	// Counts every `Humanoid` in `store` by its tier row.
	CharacterTierCounts CountCharacterTiers(engine::ecs::Store &store);

	// The `Humanoid` a selected instance stands for: itself when it is one,
	// else the nearest ancestor-or-self whose `Character` row names a live
	// humanoid. Null when the instance is not part of a character.
	engine::ecs::Entity CharacterHumanoidOf(const engine::ecs::Store &store, engine::ecs::Entity instance);

	// The first `Animator` child of `humanoid`, or null.
	engine::ecs::Entity AnimatorOfHumanoid(const engine::ecs::Store &store, engine::ecs::Entity humanoid);

	// One loaded track under an animator, as the inspector lists it.
	struct AnimatorTrackEntry {
		engine::ecs::Entity Track;
		// The `Animation` instance's name, or invalid when nothing is loaded.
		engine::core::Name Clip;
		engine::scene::AnimationTrack Row;
	};

	// Every `AnimationTrack` under `animator`, in tree order. Graph tracks and
	// action tracks alike: this is the engine half of `AnimationGraph.Describe`
	// (weights, playing clips, track count); machine state names live in the
	// Luau runtime and are not visible here.
	std::vector<AnimatorTrackEntry>
	AnimatorTracks(const engine::ecs::Store &store, engine::ecs::Entity animator);

	// The priority's name: "Core", "Idle", "Movement", "Action" or "Override".
	std::string_view DescribePriority(engine::scene::AnimationPriority priority);

	// One `MotionMatcher`, as the inspector lists it.
	struct MatcherEntry {
		engine::ecs::Entity Matcher;
		// The clip it is playing and how far into it.
		engine::core::Name Clip;
		float Time = 0.0f;
		// What its last search did. All zero on a replica, which does not search.
		engine::scene::MotionMatcherState State;
	};

	// One `FootLockController`, left foot first.
	struct FeetEntry {
		engine::ecs::Entity Controller;
		bool Held[2] = {};
		// The body's speed over the clip's.
		float Stride = 1.0f;
	};

	// One `FaceController`.
	struct FaceEntry {
		engine::ecs::Entity Face;
		engine::core::Name Expression;
		// Seconds into the line being said.
		std::optional<float> Speech;
	};

	// What chooses, corrects and animates beside the tracks.
	struct MotionView {
		std::vector<MatcherEntry> Matchers;
		std::vector<FeetEntry> Feet;
		std::vector<FaceEntry> Faces;
		// The selected part's morph targets as shown, every one it has.
		std::vector<engine::scene::MorphWeight> Morphs;

		bool Empty() const {
			return Matchers.empty() && Feet.empty() && Faces.empty() && Morphs.empty();
		}
	};

	// Reads the character `instance` belongs to. One that belongs to none is read
	// itself, with what is under it when it is a part or an animator.
	MotionView InspectMotion(const engine::ecs::Store &store, engine::ecs::Entity instance);

	// The joint count against physics' cap.
	struct JointCapView {
		// Joint rows in the world. Deduplicated when the last admission was
		// over the cap; a plain sum of the three row kinds otherwise.
		uint64_t Joints = 0;
		// `PhysicsWorkLimits::Joints` for this world.
		uint64_t Cap = 0;
		// Rows the last admission left out; zero before physics has counted.
		uint64_t Inactive = 0;

		// Whether the world holds more joints than physics solves.
		bool OverCap() const {
			return Joints > Cap;
		}
	};

	// Reads the joint count, cap and last admission of `store`.
	JointCapView ReadJointCap(engine::ecs::Store &store);

	// Whether `instance` carries a `JointInstance`, `WeldConstraint` or
	// `Constraint` row.
	bool IsJointRow(const engine::ecs::Store &store, engine::ecs::Entity instance);

	// Whether `instance` is a joint the last admission left out past the cap.
	// Disabled or unwired joints are not "past the cap"; their `Active` says so.
	bool JointPastCap(const engine::ecs::Store &store, engine::ecs::Entity instance);
}
