#pragma once

// Explicit gameplay meaning an author assigns to a part, and the lookups the
// systems that act on it share.
//
// `Walkable` feeds `physics::FindAuthoredNavmeshPath`, `Climbable` the
// character walk in `physics`, `Interactable` `Interact` below and the
// `Interacted` script signal, and `Cover` the NPC cover query in
// `script::UpdateCadenceService`. Each names the affordance by its `Id`.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// The finite semantics the data-scene export may report. A collider, mesh,
	// or surface never implies one of these meanings.
	enum class AuthoredAffordanceKind : uint8_t { None, Walkable, Climbable, Interactable, Cover };

	// One authored affordance record on a BasePart.
	struct AuthoredAffordance {
		// Stable author-assigned affordance identity.
		core::Name Id;
		// Gameplay semantic exported for this part.
		AuthoredAffordanceKind Kind = AuthoredAffordanceKind::None;
		// Whether this affordance currently participates in queries.
		bool Enabled = false;
		// Explicit padding omitted by the affordance wire form.
		uint8_t Reserved[2]{};
	};

	// How far, in studs, a character's root may be from the nearest point of an
	// Interactable part's collider and still interact with it. About two body
	// lengths of the default character, the reach of a door handle across a step.
	inline constexpr float INTERACTION_DISTANCE_STUDS = 10.0f;

	// Set by the character walk on the body that is climbing a Climbable part,
	// and removed the tick it stops. Runtime state, never saved.
	struct ClimbingAffordance {
		// The climbed part.
		ecs::Entity Surface;
		// Its affordance `Id`.
		core::Name Id;
	};

	// One affordance found near a point.
	struct AffordancePoint {
		// The part carrying it.
		ecs::Entity Part;
		// Its affordance `Id`.
		core::Name Id;
		// The point of the part's collider nearest the probe, or its centre
		// without a collider.
		core::Vector3 Position;
		// From the probe to `Position`.
		float DistanceStuds = 0.0f;
	};

	// One accepted interaction, in the order `Interact` accepted them.
	struct AffordanceInteraction {
		uint64_t Sequence = 0;
		// The Interactable part.
		ecs::Entity Part;
		// What interacted: the entity handed to `Interact`.
		ecs::Entity Character;
		// The part's affordance `Id` when it was accepted.
		core::Name Id;
	};

	// Recent interactions, read by each script runtime past its own cursor.
	// A world resource, never saved. Bounded: the oldest records drop first.
	struct AffordanceInteractionLog {
		static constexpr size_t CAPACITY = 1024;
		uint64_t NextSequence = 1;
		std::deque<AffordanceInteraction> Records;
	};

	// Why `Interact` accepted or refused.
	enum class InteractionResult : uint8_t {
		Interacted,
		// No enabled Interactable affordance carries the id.
		UnknownAffordance,
		// The character has no placed body to measure from.
		NoCharacter,
		// The body is further than `INTERACTION_DISTANCE_STUDS` from the part.
		OutOfRange,
	};

	// The enabled affordance of `kind` on `part`, or null.
	const AuthoredAffordance *ActiveAffordance(const ecs::Store &, ecs::Entity part, AuthoredAffordanceKind);

	// The part carrying the enabled affordance named `id`, or a null entity.
	// Duplicates resolve to the lowest entity id so the answer is stable.
	ecs::Entity FindAffordance(ecs::Store &, const core::Name &id);

	// Enabled affordances of `kind` whose nearest collider point lies within
	// `radiusStuds` of `position`, nearest first, ties by id text then entity.
	// Parts outside the world are skipped.
	std::vector<AffordancePoint> AffordancesNear(
		ecs::Store &, AuthoredAffordanceKind kind, const core::Vector3 &position, float radiusStuds
	);

	// Where a character is measured from: a humanoid's root part, a part
	// itself, or the root of the first humanoid under a model. Null when none
	// has a `Transform`.
	ecs::Entity CharacterBody(const ecs::Store &, ecs::Entity character);

	// The nearest enabled Interactable within `INTERACTION_DISTANCE_STUDS` of
	// `character`'s body: what an interaction prompt shows. Empty `Id` and a
	// null part when there is none.
	AffordancePoint NearestInteractable(ecs::Store &, ecs::Entity character);

	// Lets `character` interact with the Interactable affordance named `id` and
	// logs it to `AffordanceInteractionLog`, which scripts receive as the part's
	// `Interacted` signal. Refused when the id is unknown or out of reach.
	InteractionResult Interact(ecs::Store &, ecs::Entity character, const core::Name &id);
}
