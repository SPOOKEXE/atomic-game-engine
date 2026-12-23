#pragma once

// A player of a distributed world as it goes from shard to shard.
//
// A player is only let over a border when its client can follow, because the client
// is served by one host and that host changes with the shard. What the next host has
// to know of the client is on the `Player`, so it crosses with it.
//
// @tier L7 · server

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// On a `Player` whose client is connected to a shard. Saved and never sent: the
	// token is a secret between the hosts and that one client.
	struct ShardPassenger {
		// What the client shows to be given this player.
		std::array<std::byte, 32> Token{};
		// The key the client proved it has when it joined.
		std::array<uint8_t, 32> Identity{};
		// One more than the shard the client is ready to go to, or zero.
		uint32_t ReadyFor = 0;
		uint32_t Reserved = 0;
		// The last input that was used, by the client's own count, and how many were.
		// The next shard goes on after it.
		uint64_t InputThrough = 0;
		uint64_t InputsTaken = 0;

		bool operator==(const ShardPassenger &) const = default;
	};

	// The shards that own cells within `distance` metres of a place, nearest border
	// first, without the one this store is.
	std::vector<uint32_t> ShardsNear(const ecs::Store &store, const core::Vector3 &position, float distance);

	// Whether this shard has an instance. A handle it gave out stays taken when the
	// instance goes to another shard, and is still `Alive` then with nothing behind it.
	bool IsHere(const ecs::Store &store, ecs::Entity instance);

	// Whether an instance is sealed and on its way out of this shard. It is neither
	// here then, nor gone.
	bool IsSealed(const ecs::Store &store, ecs::Entity instance);

	// The player a client may claim: the one that has this token and was this key's.
	ecs::Entity PassengerOf(
		const ecs::Store &store,
		const std::array<std::byte, 32> &token,
		const std::array<uint8_t, 32> &identity
	);

	void RegisterShardPassengerComponent();
}
