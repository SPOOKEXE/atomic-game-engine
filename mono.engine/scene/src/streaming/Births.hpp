#pragma once

// What `Characters.cpp`, `CellSimulation.cpp` and `ShardCrossing.cpp` ask of
// `ShardBirths.cpp`. That header draws the way a character goes.

#include "ShardSets.hpp"

#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// Takes the body a player has and sends them for the next one, in a shard that does
	// not make it itself.
	bool LeaveForBirth(ecs::Store &store, ecs::Entity player);
	// Whether this shard makes the character a player waits for, now.
	bool IsBornHere(const ecs::Store &store, ecs::Entity player);
	// Says that the character was made. It rests when another shard is to have it.
	//
	// @param model Null when it could not be made, and the player stays here then.
	void WasBorn(ecs::Store &store, ecs::Entity player, ecs::Entity model);
	// Says that nothing of it is to go anywhere any more. A shard other than the home one
	// hears `CharacterAdded` now, because the character stands in it.
	void EndBirth(ecs::Store &store, ecs::Entity player);
	// Adds the players who go for a character.
	void TakeUnborn(const ecs::Store &store, size_t most, std::vector<LeavingSet> &out);
	// Says that a set stays, so that nobody waits for what is in it.
	void KeepsBirths(ecs::Store &store, const LeavingSet &set);

	// In Characters.cpp. Lets scripts hear of a character another shard made.
	void NoteCharacterAdded(ecs::Store &store, ecs::Entity player, ecs::Entity model);
}
