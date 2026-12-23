#pragma once

// What a server that runs one shard keeps of clients that come from another shard, or
// are about to go to one. `ServerCrossings.cpp` works on it.

#include <engine/game/ShardFollow.hpp>
#include <engine/replication/Protocol.hpp>
#include <engine/world/PresentationBus.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace server {
	struct ShardClients {
		engine::world::PresentationAddress Endpoint;

		// How a client of ours reaches another shard, by its name.
		struct Route {
			engine::world::PresentationAddress Asked;
			engine::game::ShardFollowMessage Message;
			double AskAt = 0.0;
			double HeardAt = 0.0;
		};
		std::map<std::string, Route> Routes;

		// One of our clients, by its slot.
		struct Traveller {
			engine::replication::ClientId Client;
			// Copied from the player, who is not here to ask once it has gone.
			engine::game::ShardFollowToken Token{};
			uint32_t ReadyFor = 0;
			// Its player is sealed, or at the home shard for a character. It is sent nothing,
			// or it would see itself go.
			bool Passing = false;
			// The shard its player has gone to.
			uint32_t GoneTo = 0;
			// When its player had gone, or zero.
			double LeftAt = 0.0;
			// The shard its next body will stand in, asked from time to time while it
			// waits for one, and until when that is good.
			std::optional<uint32_t> SpawnsIn;
			double SpawnAskAt = 0.0;
			double SpawnUntil = 0.0;
			// When it was last told of each shard near it.
			std::map<uint32_t, double> ToldAt;
		};
		std::unordered_map<uint32_t, Traveller> Travellers;

		// A client that is here before its player.
		struct Claim {
			engine::replication::ClientId Client;
			engine::game::ShardFollowMessage Request;
			double Until = 0.0;
		};
		std::vector<Claim> Claims;

		// Players here whose client has not come yet, and since when.
		std::map<uint64_t, double> Arrivals;

		// A client whose connection ended.
		void Forget(engine::replication::ClientId client) {
			const auto found = Travellers.find(client.Index);
			if (found != Travellers.end() && found->second.Client == client) Travellers.erase(found);
			std::erase_if(Claims, [client](const Claim &claim) { return claim.Client == client; });
		}
	};
}
