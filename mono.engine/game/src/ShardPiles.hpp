#pragma once

// Gives every pile of bodies over a border to one shard.
//
// A body that touches the moving copy of one next door is in two solvers, and each of
// them takes the other body for a wall. So the two shards tell each other how many
// subtrees each has in the pile, and the smaller part goes to the other shard. With as
// many on both sides it goes to the shard whose name comes first. Both read the same two
// numbers in the same tick, so exactly one of them hands over.

#include <engine/ecs/StoreFwd.hpp>

namespace engine::game {
	// Called by `RegisterGameClasses`, ahead of the first world.
	void RegisterShardPiles();

	// Lets a shard do that. `OpenWorldShard` calls it.
	bool OpenShardPiles(ecs::Store &store);
}
