#pragma once

// Copies of what stands past the border of a shard.
//
// Each shard asks its neighbours, between simulation and physics, for what is within a
// margin of its cells. They answer with the instances it lacks and the poses that
// changed, and it holds them as **ghosts**: under the handles they have in the other
// shard, still, and marked with the shard that owns them. A ghost is solid, found by
// queries and sent to clients. It is never simulated here, runs no script and never
// feels a push.
//
//     Collect  what I have of yours, and who here is near you
//     Serve    what is new, what moved, what is gone
//     Apply    written over the ghosts, in the order of shard names
//
// The home shard has a copy of every player's character, wherever that is, because the
// scripts of the game run there. One that is past the margin is told of a few times a
// second. No client is sent it, as it is out of everybody's range.
//
// The states of a character that was copied are heard as they are told, so a short one is
// missed. Its death never is: `Died` is heard once in each shard that has the copy.
//
// The margin is the world's `LeaveRange`, so a client never sees where its shard ends.
// Nothing is kept of this in a save but the ghosts. After a restart, or a tick that was
// cancelled half way, a neighbour sends all of it again over some ticks, and what it
// does not name by the end is dropped.
//
// @tier L7 · server

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::world {
	struct InterestSource;
}

namespace engine::scene {
	// On every instance of a copy. Never replicated.
	struct ShardGhost {
		// The shard that has the real one.
		uint32_t Owner = 0;
		// One for a row all shards have (`ShardCommons.hpp`), zero for one from past a border.
		uint32_t Common = 0;
		// One for a part its owner may move. The copy itself has no `Simulated`, so it stands still.
		uint32_t Moves = 0;

		bool operator==(const ShardGhost &) const = default;
	};

	namespace shard_ghost_limits {
		// Subtrees one shard holds of another, nearest to the border first.
		inline constexpr size_t SUBTREES = 16'384;
		// Instances in one subtree, and the bytes of one.
		inline constexpr size_t INSTANCES = 4'096;
		inline constexpr size_t BYTES = 256 * 1024;
		// Poses in one answer.
		inline constexpr size_t POSES = 8'192;
		// Players and leases one shard names to another.
		inline constexpr size_t VISITORS = 128;
		// Bytes all answers of one tick may take, shared by every pair of neighbours. The
		// exchange carries 1 MB for all worlds.
		inline constexpr size_t TICK_BYTES = 896 * 1024;
	}

	// Lets a shard exchange ghosts. Called by `game::OpenWorldShard`.
	bool OpenShardGhosts(ecs::Store &store);

	// Whether an instance is the copy of one in another shard.
	bool IsGhost(const ecs::Store &store, ecs::Entity instance);

	// Which world has the real one, for a message to an author. Empty for what is not a
	// ghost.
	std::string GhostOwnerOf(const ecs::Store &store, ecs::Entity instance);

	// Appends who in the neighbouring shards is near this one, so cells here run and are
	// in the world for somebody who looks at them from there.
	void AppendShardVisitors(const ecs::Store &store, std::vector<world::InterestSource> &out);

	// Called by `RegisterStreamingComponents`.
	void RegisterShardGhostComponents();
}
