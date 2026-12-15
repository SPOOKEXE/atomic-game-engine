#pragma once

// Which streaming cells each connected player is sent.
//
// The world says what comes and goes together and where it is; the arithmetic
// is `replication::SpatialInterest`'s. This is the part that knows what a
// player and a character are.

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/replication/SpatialInterest.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/world/CellDemand.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <cstdint>
#include <map>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace server {

	// One connected player, as a publish sees it.
	struct CellViewer {
		engine::replication::ClientId Client;
		// Its `Player` instance.
		engine::ecs::Entity Player;
		// Whether its link failed to carry the last publish.
		bool Behind = false;
	};

	// Spatial interest for the world one server streams.
	class CellInterest {
	  public:
		// Settles who is near what for this publish. On the world's thread,
		// before `Authority::Publish`.
		//
		// A world that does not stream costs one lookup, and everything in it is
		// everybody's.
		void Prepare(const engine::ecs::Store &store, std::span<const CellViewer> viewers, uint64_t tick);

		// As `SpatialInterest::Narrow`. Safe on every publishing lane.
		//
		// A client with no player is sent what another world's windows show of
		// this one: it draws them, or it is about to come through.
		void Narrow(
			engine::replication::ClientId client,
			std::span<const engine::ecs::Entity> candidates,
			std::span<uint8_t> accepted
		) const {
			if (Streaming)
				Spatial.Narrow(Bodies.contains(client.Index) ? client : VISITOR, candidates, accepted);
		}

		// Whether the world streams at all.
		bool Active() const {
			return Streaming;
		}

		// The ranges and cells behind it, for a diagnostic.
		const engine::replication::SpatialInterest &Interest() const {
			return Spatial;
		}

	  private:
		// Stands for every client with no player. No connection is this one.
		static constexpr engine::replication::ClientId VISITOR{0xFFFF'FFFEu, 1};

		// What a regrouping was made from. Any difference makes another.
		struct Key {
			uint64_t Identity = 0;
			uint64_t Layout = 0;
			uint64_t Parents = 0;
			uint64_t Members = 0;
			uint64_t Coverage = 0;
			uint64_t Overrides = 0;
			uint64_t Declarations = 0;

			bool operator==(const Key &) const = default;
		};

		void Regroup(const engine::ecs::Store &store);
		void FollowMoves(const engine::ecs::Store &store);

		engine::replication::SpatialInterest Spatial;
		bool Streaming = false;
		Key Taken;
		engine::scene::StreamingSettings Settings;
		std::vector<engine::scene::StreamedSubtree> Subtrees;
		// The group each lead moves, and how far its pivot is from the lead.
		struct Mover {
			uint32_t Group = 0;
			engine::core::Vector3 Offset;
		};
		std::unordered_map<uint64_t, Mover> Movers;
		uint64_t TransformVersion = 0;
		// What each client last asked for with a body, so one waiting to respawn
		// keeps what it was looking at.
		struct Standing {
			uint32_t Generation = 0;
			std::vector<engine::world::InterestSource> Body;
			// What `Body`'s positions are relative to.
			engine::world::WorldOrigin Origin;
		};
		std::map<uint32_t, Standing> Bodies;
		std::vector<engine::world::InterestSource> Sources;
	};
}
