#pragma once

// `AffordanceService` and the `Interacted` signal: the script face of the
// authored affordances in `scene/AuthoredAffordance.hpp`.
//
// Everything is named by the affordance `Id`. `FindAffordance` turns one back
// into its part, `GetNearestInteractable` is what an interaction prompt shows,
// `Interact` accepts an interaction in reach and fires the part's `Interacted`
// signal at the next barrier, and `GetClimbing` names the Climbable a
// character is on. The prompt's drawing and key are the game's: a client
// script reads the nearest id and asks the server to `Interact`.
//
// @tier L9 · shared

#include <engine/script/Codec.hpp>

#include <cstdint>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	struct AffordanceInteraction;
}

namespace engine::script {
	struct ServiceSurface;

	// The first interaction sequence a runtime created now will deliver, so it
	// hears interactions its own first run asks for and none from before it.
	[[nodiscard]] uint64_t FirstAffordanceInteraction(const ecs::Store &store);

	// Interactions logged at or after `cursor`, oldest first, and moves
	// `cursor` past them. Records whose part is gone are skipped: nothing can
	// be connected to it.
	[[nodiscard]] std::vector<scene::AffordanceInteraction>
	TakeAffordanceInteractions(const ecs::Store &store, uint64_t &cursor);

	// The `Interacted` handler's table without `Character`, which each language
	// adds as an instance: `{ Id: string }`.
	[[nodiscard]] ScriptValue AffordanceInteractionPayload(const scene::AffordanceInteraction &interaction);

	// The service both VMs install.
	const ServiceSurface &AffordanceServiceSurface();
}
