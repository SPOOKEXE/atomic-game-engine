#pragma once

// Handing a body from one shard to the next.
//
// A body, with everything joined to it, changes shard once it is well past the
// border. It is sealed with `ecs::Store::Shelve`, so it keeps its handles, its
// velocity and all it holds, and a script in it starts from the top over there. It
// misses no tick: the shard that has it lets go between two ticks, and the other one
// has it in the next.
//
// Refused, and stopped at the border instead: a set with a player in it, one joined
// to something that stays, one that is over `world::shard_transfer_limits`, and one
// that holds what cannot be saved.
//
// @tier L7 · server

#include <engine/world/ShardTransfer.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// Seals every set that is to leave this shard, as `ShardTransferCallbacks::Offer`.
	void SealLeavingSets(ecs::Store &store, size_t bytes, std::vector<world::ShardOffer> &out);

	// Puts back what was sealed and nobody took. It stops at the border then, and is
	// offered again after a while.
	void ReleaseSealedSets(ecs::Store &store);

	// Takes a set out of this shard for good, or lets one in.
	//
	// What comes in is in the cell it stands in from then on, and under Workspace when
	// its own parent was only in the other shard.
	//
	// @return False when the bytes cannot be read here. `CheckShardOffer` said they can.
	bool TakeShardTransfer(ecs::Store &store, const world::ShardTransfer &transfer);

	// Whether an offer reads back as exactly the instances it names, with every body
	// at a finite place.
	bool CheckShardOffer(const world::ShardOffer &offer);

	// All of it, for `Driver::SetShardTransfers` and `TickExchangeHost`.
	world::ShardTransferCallbacks ShardTransfers();
}
