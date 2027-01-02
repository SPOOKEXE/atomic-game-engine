#pragma once

// The next character of a player of a distributed world.
//
// Scripts outside cells run in the home shard, and it is they who dress a character in
// `CharacterAdded`. So the home shard makes every character, whichever shard has the
// player:
//
//     the shard the player died in    the home shard          the shard of the spawn
//     the body goes, the player goes ->
//                                      makes the character,
//                                      runs CharacterAdded
//                                      both go              -> it stands
//
// The character rests until it stands where it belongs, and its own scripts start there.
//
// @tier L7 · server

#include <engine/ecs/Entity.hpp>

#include <cstdint>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// On a `Player` from the end of one character until the next one stands. Other shards
	// see it on their copy, and clients never do.
	struct ShardBirth {
		enum class Stage : uint32_t {
			// Goes to the home shard without a body.
			Wanted,
			// Made there, for a player who came for it, and leaves at once.
			Passing,
			// Made there for a player of the home shard, whose client has to be ready first.
			Waiting,
			// The player was too much to send, so this shard makes the character after all.
			Here,
		};
		Stage At = Stage::Wanted;

		bool operator==(const ShardBirth &) const = default;
	};

	// Asks for a player's next character. `UpdateRespawns` does the rest.
	void WantCharacter(ecs::Store &store, ecs::Entity player);

	// Whether a player who is in another shard now is only there for a character, and is
	// not yet where they will play.
	bool IsBeingBorn(const ecs::Store &store, ecs::Entity player);

	// Whether an instance is a player's, or their character's, who is on the way to where
	// the character will stand. Its scripts start there.
	bool WaitsForBirth(const ecs::Store &store, ecs::Entity instance);

	// Called by `RegisterStreamingComponents`.
	void RegisterShardBirthComponent();
}
