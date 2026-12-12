#pragma once

// Default overhead nameplates for player characters.
// @tier L9 · shared

#include <cstddef>

namespace engine::ecs {
	class Store;
}

namespace engine::script {
	// The child name a default nameplate has under a character model.
	inline constexpr const char *NAMEPLATE_NAME = "Nameplate";

	// Gives each player's living character a `BillboardGui` named `Nameplate`
	// over its Head (or root part) showing `PlayerIdentity.DisplayName`, falling
	// back to the player's Name when the display name is empty. An existing
	// nameplate keeps its authored layout and only has its label text refreshed,
	// so a game may restyle or destroy it. The owner never sees their own plate.
	// Runs on the authority; the plate replicates as ordinary character content.
	//
	// @return How many nameplates were created or had their text changed.
	size_t SyncNameplates(ecs::Store &store);
}
