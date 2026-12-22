#pragma once

// What a world knows about being one shard of a distributed world.
//
// `game::OpenWorldShard` writes it once. From then on the world simulates only the
// cells it owns. Its borders are closed: a body that gets into a cell another shard
// owns stops there with its velocity kept, as it does in a cell that rests. What is
// outside every cell is simulated on the home shard, and stands still in the copies
// the others hold.
//
// @tier L7 · server

#include <engine/world/CellTable.hpp>

#include <cstdint>

namespace engine::scene {

	// Resource: which shard this world is, and who owns every cell. Saved, so a
	// shard brought back from a checkpoint is not opened a second time. Never
	// replicated.
	struct WorldShard {
		world::CellTable Table;
		uint32_t Shard = 0;
		// A digest of every handle the world had loaded, before it dropped the
		// cells it does not own.
		uint64_t Authored = 0;

		bool IsHome() const {
			return Shard == 0;
		}
		// @param cell  What `space.OwnerOf` said of a position.
		// @param space This world's, from `StreamingSpaceOf`.
		bool Owns(const world::CellUnit &cell, const world::CellSpace &space) const {
			return Table.OwnerOf(cell, space).Shard == Shard;
		}
	};

	// Called by `RegisterStreamingComponents`.
	void RegisterWorldShardComponent();
}
