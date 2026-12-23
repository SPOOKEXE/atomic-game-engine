#pragma once

// Turns a world that was just loaded into one shard of a distributed world.
//
// @tier L9 · server

#include <engine/world/CellTable.hpp>
#include <engine/world/ShardTransfer.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::game {

	// Makes a whole world one shard of `table`: checks that it can be split there,
	// drops the cells other shards own, gives it a block of handles of its own and
	// closes its borders. Scripts outside cells are disabled on every shard but the
	// home shard.
	//
	// Runs on a world as it was loaded, with its cells assigned and before a script
	// has run. A shard that came back from a checkpoint is open already, and only
	// takes the newer table and block.
	//
	// Refused, with a reason an author or operator can act on: a world that does not
	// stream, one whose origin may move, and a joint or weld between two shards.
	//
	// @param block The block of handles this run of the shard mints from. No other
	//              shard and no earlier run may have had it.
	// @param error Receives the reason.
	// @return A digest of every handle that was loaded, which is the same on every
	//         shard of one world. Nothing when refused. The world is as it was then.
	std::optional<uint64_t>
	OpenWorldShard(
		ecs::Store &store, const world::CellTable &table, uint32_t shard, uint32_t block, std::string &error
	);

	// Everything that stands in a cell of a whole world, for `world::Driver::Distribute`.
	// Asked before the world is opened as a shard and drops the cells of others.
	std::vector<world::LoadedInstance> LoadedInCells(ecs::Store &store, const world::CellTable &table);
}
