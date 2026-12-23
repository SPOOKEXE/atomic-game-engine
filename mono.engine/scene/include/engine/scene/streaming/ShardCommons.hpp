#pragma once

// What every shard of a world has the same: the instances outside cells, and the list of
// players.
//
// The home shard writes what is outside cells, and each shard writes the players it has.
// The home shard tells the others about both, on the exchange `ShardGhosts.hpp` opens, so
// each shard speaks to one other and not to all of them. A row that is not a shard's own
// is a copy like any other: it is marked `ShardGhost`, and a script that writes one is
// told who owns it.
//
// A service is the same instance everywhere and stays unmarked, because each shard puts
// its own parts in `Workspace`. Only its properties belong to the home shard, and so do
// the tables a world has one of, such as collision groups and surfaces.
//
// @tier L7 · server

#include <engine/ecs/Entity.hpp>

#include <functional>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// Calls `body` with every instance of this world that all of its shards have, parents
	// first.
	void EachCommon(const ecs::Store &store, const std::function<void(ecs::Entity)> &body);

	// Marks those a shard loaded and does not own. `game::OpenWorldShard` calls it once.
	void MarkCommons(ecs::Store &store);

	// Whether `instance` is a service whose properties another shard owns.
	bool IsHomeService(const ecs::Store &store, ecs::Entity instance);

	// Whether a player who just appeared in `Players` was in this world already and only
	// changed shard, so nobody has joined.
	bool WasPlaying(const ecs::Store &store, ecs::Entity player);

	// Whether instances leave this store now because another shard takes them, so a player
	// among them has not left the world.
	bool IsHandingOver(const ecs::Store &store);

	// Says that a player is in this shard only until they are sent to the one of their
	// spawn. No script and no other shard is told of them, because that shard makes the
	// player who joins.
	void HoldForSpawn(ecs::Store &store, ecs::Entity player);

	// Whether a player waits to be sent on.
	bool IsHeldForSpawn(const ecs::Store &store, ecs::Entity player);

	// Lets a player who waited join this shard, because the spawn is here by now.
	void ReleaseHeld(ecs::Store &store, ecs::Entity player);

	// Called by `RegisterStreamingComponents`.
	void RegisterShardCommonComponents();
}
