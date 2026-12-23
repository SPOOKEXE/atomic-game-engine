#pragma once

// What a world knows about being one shard of a distributed world.
//
// `game::OpenWorldShard` writes it once. From then on the world simulates only the
// cells it owns. A body that gets well into a cell of another shard is handed to it
// (`ShardCrossing.hpp`), and stops there with its velocity kept when that shard
// cannot take it, as it does in a cell that rests. What is outside every cell is
// simulated on the home shard, and stands still in the copies the others hold.
//
// @tier L7 · server

#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/world/CellTable.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// What has been sealed for another shard, until the driver says who has it.
	struct SealedSet {
		std::vector<uint64_t> Handles;
		std::vector<std::byte> Bytes;
	};

	// The cell that is on its way to another shard.
	struct LeavingCell {
		world::CellUnit Unit;
		// Why it is not out of the world yet, for an operator.
		std::string_view Held;
	};

	// Resource: which shard this world is, and who owns every cell. Saved, so a
	// shard brought back from a checkpoint is not opened a second time. Never
	// replicated.
	struct WorldShard {
		world::CellTable Table;
		uint32_t Shard = 0;
		// A digest of every handle the world had loaded, before it dropped the
		// cells it does not own.
		uint64_t Authored = 0;
		// Where the whole world put a player who is on no team, and the pad that
		// was. The pad may be in a cell that only another shard has, so
		// `FindSpawn` cannot find it here.
		core::CFrame Spawn;
		ecs::Entity SpawnPad;
		// The last entry of the driver's transfer log this world has taken in.
		uint64_t Applied = 0;
		std::vector<SealedSet> Sealed;
		// The revision of the table it dropped the cells of others by.
		uint64_t OpenedAt = 0;
		// Never saved, so a shard that comes back has the cell as one that rests.
		std::optional<LeavingCell> Leaving{};

		bool IsHome() const {
			return Shard == 0;
		}
		// @param cell  What `space.OwnerOf` said of a position.
		// @param space This world's, from `StreamingSpaceOf`.
		bool Owns(const world::CellUnit &cell, const world::CellSpace &space) const {
			return Table.OwnerOf(cell, space).Shard == Shard;
		}
	};

	// The world a player's next body belongs in, when that is another shard of this
	// world. Nothing in a world that is not split and for a player at home here.
	core::Name SpawnShardOf(const ecs::Store &store, ecs::Entity player);

	// Called by `RegisterStreamingComponents`.
	void RegisterWorldShardComponent();
}
