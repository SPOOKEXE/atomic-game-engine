#pragma once

// How much simulation a character gets this tick: its tier, why, and when it
// last stepped.
//
// `CharacterFidelity` is a runtime row on the `Humanoid`, written by
// `character.tier` on the authority before `character.step`. A snapshot keeps
// it, as it keeps `CharacterIntent`, so a restored world schedules the same
// ticks; the wire never carries it (`LastStepTick` moves every step) and a
// portal transfer leaves it behind for the destination to derive.
//
// Scheduling is by fixed tick only. A character of interval `n` steps on the
// ticks where `(tick + phase) % n == 0`, the phase coming from its entity id,
// and never later than `n` ticks after its last step; its `ctx.DeltaTime` is
// the ticks since that step times the fixed delta.
//
// @tier L7 · shared
// @since v0.26

#include <engine/ecs/Entity.hpp>

#include <cstdint>
#include <optional>
#include <string_view>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	struct UpdateCadence;

	// How much of the step a character gets. Crosses to scripts as its name.
	enum class SimulationTier : uint8_t {
		// `Step` and `Animate` every tick.
		Full = 0,
		// Every second tick.
		Reduced = 1,
		// Every fourth tick; the graph plays its base layer only.
		Coarse = 2,
		// No `Step` or `Animate`; it still falls and lands every eighth tick.
		Dormant = 3,
	};

	// Why a character has its tier. Crosses to scripts as its name.
	enum class FidelityReason : uint8_t {
		// A player possesses it.
		Possessed = 0,
		// A script marked it with `CharacterService:SetImportant`.
		Important = 1,
		// Damage, a `Dead` or `Physics` state, or `CharacterService:Promote`.
		Promoted = 2,
		// Within `ReducedDistance` of the nearest viewer.
		Near = 3,
		// Past `ReducedDistance` of the nearest viewer.
		Far = 4,
		// No viewer exists, so nothing is degraded.
		Unobserved = 5,
		// `CharacterFidelitySettings::Enabled` is off.
		Disabled = 6,
	};

	// The tier row on a `Humanoid`.
	//
	// Widest first with explicit padding: a snapshot writes the object
	// representation.
	struct CharacterFidelity {
		// The tick of the last `Step` (or fall), zero before the first.
		uint64_t LastStepTick = 0;

		// Full fidelity is held through this tick.
		uint64_t PromotedUntilTick = 0;

		// `Humanoid.Health` as last seen; a drop promotes.
		float LastHealth = 0.0f;

		// `CharacterState::Revision` as last seen; a change into `Dead` or
		// `Physics` promotes.
		uint32_t StateRevision = 0;

		// Tick multiple between steps: 1, 2, 4 or 8.
		uint32_t Interval = 1;

		// Ticks the last step covered; `ctx.DeltaTime` is this times the
		// fixed delta.
		uint16_t StepTicks = 1;

		SimulationTier Tier = SimulationTier::Full;
		FidelityReason Reason = FidelityReason::Unobserved;

		// Held at Full by `CharacterService:SetImportant`.
		bool Important = false;

		// Explicit padding.
		uint8_t Reserved[7] = {};
	};

	// The world's tier policy: distances to the nearest viewer, in metres.
	// A world resource; `CharacterService:SetFidelitySettings` writes it.
	struct CharacterFidelitySettings {
		// Below this a character is Full.
		float ReducedDistance = 25.0f;
		// Below this it is Reduced.
		float CoarseDistance = 50.0f;
		// Below this it is Coarse, past it Dormant.
		float DormantDistance = 100.0f;
		// A tier changes only once the distance is this far past a boundary.
		float Hysteresis = 3.0f;
		// How long damage or a `Dead` or `Physics` state holds Full.
		float PromotionSeconds = 2.0f;
		// Off makes every character Full.
		bool Enabled = true;
		// Explicit padding.
		uint8_t Reserved[3] = {};
	};

	// How many ticks a tier waits between steps.
	uint32_t TierInterval(SimulationTier tier);

	// The names scripts see.
	std::string_view DescribeTier(SimulationTier tier);
	std::string_view DescribeReason(FidelityReason reason);

	// The tier for a viewer distance, keeping `current` until the distance is
	// `Hysteresis` past the boundary it would cross.
	SimulationTier
	TierForDistance(const CharacterFidelitySettings &settings, float distance, SimulationTier current);

	// The stable phase of `humanoid` within `interval`.
	uint32_t FidelityPhase(ecs::Entity humanoid, uint32_t interval);

	// The ticks a step at `tick` covers, or zero when the character is not due.
	// Due on its phase slot, and never more than `Interval` ticks after the last
	// step; a first step covers one tick.
	uint32_t StepTicksDue(const CharacterFidelity &fidelity, ecs::Entity humanoid, uint64_t tick);

	// What `character.tier` counted on its last run.
	struct FidelityCounts {
		uint32_t Tiers[4] = {};
		uint32_t Promotions = 0;
	};

	// `character.tier`: gives every enabled humanoid a row and decides its
	// tier from possession, `Important`, promotion and the distance to the
	// nearest viewer: possessed characters' roots, and the active camera where
	// a local player exists (a dedicated server's camera watches nothing).
	// Sets the `character.tier.*` gauges and counts `character.tier.promotions`.
	// Does nothing on a replica.
	FidelityCounts UpdateCharacterFidelity(ecs::Store &store);

	// The tier row of `humanoid`, or null.
	const CharacterFidelity *FidelityOf(const ecs::Store &store, ecs::Entity humanoid);

	// Holds `humanoid` at Full for `seconds` from this tick. Refused on a
	// replica or for anything without a row-capable `Humanoid`.
	bool PromoteCharacter(ecs::Store &store, ecs::Entity humanoid, float seconds);

	// Marks `humanoid` important (always Full) or not.
	bool SetCharacterImportant(ecs::Store &store, ecs::Entity humanoid, bool important);

	// The pose cadence presentation uses for an animator under a character
	// with no authored `UpdateCadence`: the visual-pose interval of its tier
	// (the row's when this world decides tiers, otherwise the distance from the
	// active camera under the world's settings), phased by the model's name.
	// Nothing for an animator outside a character.
	std::optional<UpdateCadence> CharacterPoseCadence(const ecs::Store &store, ecs::Entity animator);

	// Registers `scene.CharacterFidelity` and `scene.CharacterFidelitySettings`.
	void RegisterFidelityComponents();
}
