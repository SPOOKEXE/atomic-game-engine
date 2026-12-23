#pragma once

// Bodies that touch over a border and so have to be solved by one shard.
//
// `game/src/ShardPiles.hpp` finds them, because only physics knows what touches. A pile that
// is handed over stands in the cells of one shard and is simulated by another: each of
// its subtrees is a **guest** there until it has touched nothing of that shard's for a
// while. Then it is taken for what it is, a body in another shard's cell, and goes back.
//
// @tier L7 · server

#include <engine/ecs/Entity.hpp>

#include <cstdint>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// On the root of a subtree another shard simulates here. Saved, never replicated.
	struct ShardGuest {
		// This store's ticks when it came and when it last touched something of this
		// shard's. Zero until this shard has looked at it.
		uint64_t Since = 0;
		uint64_t Touched = 0;
		// Ticks it stays here at least, for a player whose cell comes after it.
		uint64_t Holds = 0;

		bool operator==(const ShardGuest &) const = default;
	};

	// Asks for a pile to go to another shard as a guest at the end of this tick.
	//
	// It goes whole, with all that joints connect to it and with a player whose client can
	// follow, or it stays.
	//
	// @param roots The streamed roots of its bodies.
	// @param holds `ShardGuest::Holds`.
	void OfferPile(ecs::Store &store, std::vector<ecs::Entity> roots, uint32_t to, uint64_t holds = 0);

	// Called by `RegisterStreamingComponents`.
	void RegisterShardPileComponents();
}
