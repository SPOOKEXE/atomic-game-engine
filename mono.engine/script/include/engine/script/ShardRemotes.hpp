#pragma once

// RemoteEvents, RemoteFunctions and text chat in a world that is split into shards.
//
// A client talks to the shard its player is in, and the handler may be in another. So
// what a client sends goes to every shard, and a shard that has no handler for it drops
// it. What a server script sends to a player elsewhere goes to the shard that has the
// player. All of it passes through the home shard, a tick for each step.
//
// What a player says stays in order as long as they stay in one shard. When they cross,
// what they say next goes from the new shard, and is behind what they said before unless
// more than `CALLS` or `BYTES` of that still wait.
//
// What server scripts send them stays in order as well. The shard they left passes on what
// still waits for them and says when that was all, and the next shard sends them nothing
// before that, for a second at most.
//
// The home shard takes what a player says from the shard they are in, or were in last, and
// from no other.
//
// Text chat goes the same way, but only the home shard decides about a message. See
// `TextChatService.hpp`.
//
// A call is kept until the next shard says it has it, so a tick that was cancelled loses
// none. A shard that dies loses those it had not passed on.
//
// @tier L9 · server

#include <engine/ecs/StoreFwd.hpp>

#include <cstddef>

namespace engine::script {
	namespace shard_remote_limits {
		// Calls waiting for one shard, and those from one player among them.
		inline constexpr size_t WAITING = 4'096;
		inline constexpr size_t WAITING_PER_PLAYER = 256;
		// Those that tell a player that what they said was refused.
		inline constexpr size_t REFUSALS_PER_PLAYER = 8;
		// Bytes and calls in one message.
		inline constexpr size_t BYTES = 128 * 1024;
		inline constexpr size_t CALLS = 1'024;
	}

	// Lets a shard pass calls on. Called by `game::OpenWorldShard`.
	bool OpenShardRemotes(ecs::Store &store);

	// Registers the queues, which are never saved.
	void RegisterShardRemoteComponents();
}
