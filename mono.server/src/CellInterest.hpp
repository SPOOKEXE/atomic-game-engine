#pragma once

// Which streaming cells each connected player is sent.
//
// The world says what comes and goes together and where it is; the arithmetic
// is `replication::SpatialInterest`'s. This is the part that knows what a
// player and a character are.

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/replication/SpatialInterest.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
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

namespace engine::replication {
	class Authority;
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

		// Says that a player's machine has no group region yet, so they are let into
		// none before the first publish.
		static void Welcome(engine::ecs::Store &store, engine::ecs::Entity player);

		// Writes on each player which groups their machine has all of, so nobody
		// is let into one that is not there for them (`scene::RegionPasses`). After
		// `Prepare`, before the publish that carries it.
		//
		// A group once had is kept for as long as it is asked for: a part a script
		// puts in it later does not stop who is already inside.
		void WritePasses(
			engine::ecs::Store &store,
			std::span<const CellViewer> viewers,
			const engine::replication::Authority &authority
		);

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

		// What somebody stands on in a group, sorted: the parts that collide and
		// are no bodies.
		struct Ground {
			std::vector<engine::ecs::Entity> Still;
			// Those something moved since the last publish, whose place is new
			// again before it is confirmed.
			std::vector<engine::ecs::Entity> Moved;
		};
		Ground GroundOf(const engine::ecs::Store &store, uint32_t number) const;
		void FollowMoves(const engine::ecs::Store &store);

		engine::replication::SpatialInterest Spatial;
		bool Streaming = false;
		Key Taken;
		engine::scene::StreamingSettings Settings;
		engine::scene::StreamingRegions Regions;
		// Whose positions `Spatial` goes by.
		engine::world::CellSpace Space;
		// What is in each group region, by its number.
		std::map<uint32_t, std::vector<engine::ecs::Entity>> Contents;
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
			// The regions that asked for something for it, sorted by number.
			std::vector<uint32_t> Held;
		};
		std::map<uint32_t, Standing> Bodies;
		std::vector<engine::world::InterestSource> Sources;
		std::vector<engine::world::CellHold> Holds;
		std::vector<uint32_t> WindowHeld;
	};
}
