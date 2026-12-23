#pragma once

// What `RemoteEvent.cpp` and `ShardRemotes.cpp` ask of each other.

#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>

#include <cstddef>
#include <functional>
#include <span>
#include <vector>

namespace engine::script {
	// In RemoteEvent.cpp.

	// Queues what a player in another shard sent, as `AcceptRemoteEvent` does.
	bool AcceptShardRequest(ecs::Store &store, std::span<const std::byte> message, ecs::Entity sender);
	// Queues what another shard sends to a player.
	bool AcceptShardPush(ecs::Store &store, std::span<const std::byte> message, ecs::Entity player);
	// Takes what is waiting for players who are in another shard, in order for each.
	void
	TakeFarPushes(ecs::Store &store, const std::function<void(ecs::Entity, std::vector<std::byte>)> &body);

	// In ShardRemotes.cpp.

	// Sends what a client of this shard said to the other shards.
	//
	// @return False in a world that is not split.
	bool PassRequestOn(ecs::Store &store, std::span<const std::byte> message, ecs::Entity sender);
	// Whether a call nobody here listens to is certainly kept by the home shard.
	bool IsKeptElsewhere(const ecs::Store &store);
}
