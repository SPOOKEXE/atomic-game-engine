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
		void Prepare(engine::ecs::Store &store, std::span<const CellViewer> viewers, uint64_t tick);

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

		// What the groups were made from. Any difference makes all of them again.
		struct Key {
			uint64_t Identity = 0;
			uint64_t Declarations = 0;
			engine::ecs::Entity Workspace;
			engine::world::CellGrid Grid;

			bool operator==(const Key &) const = default;
		};

		// What an instance under Workspace is joined to when it is in no subtree
		// that comes and goes: always loaded with everything in it, or holding
		// others that are looked at on their own.
		static constexpr uint32_t OUTSIDE = 0xFFFF'FFF0u;
		static constexpr uint32_t HOLDER = 0xFFFF'FFF1u;

		// Lists in `Changed` what may be grouped otherwise than it was.
		//
		// @return `false` when the list is not complete.
		bool TakeChanges(engine::ecs::Store &store);
		// Groups everything again.
		void Regroup(const engine::ecs::Store &store);
		// Groups again what is in a subtree that something came to, left or was
		// moved in, and nothing else.
		void FollowTree(engine::ecs::Store &store);
		// Finds out what an instance is joined to from what its parent is, and the
		// same for everything in it when that has changed.
		//
		// @param put Keeps the answer.
		template <class Put>
		void
		Settle(const engine::ecs::Store &store, engine::ecs::Entity instance, uint32_t parent, Put &&put);
		// The group of a subtree root, given one when it has none.
		uint32_t GroupFor(engine::ecs::Entity root);
		// Where a group is and what moves it.
		engine::replication::SpatialGroup Place(const engine::ecs::Store &store, uint32_t group);
		// Marks a group to be placed again.
		void Touch(uint32_t group);
		void Retire(uint32_t group);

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
		// arch-waiver ecs-copy: taken once a tick, so every viewer of it is judged by the same.
		engine::scene::StreamingSettings Settings;
		engine::scene::StreamingRegions Regions;
		// Whose positions `Spatial` goes by.
		engine::world::CellSpace Space;
		// One subtree that comes and goes, by the number `Spatial` has for it.
		struct Subtree {
			engine::ecs::Entity Root;
			// The part that moves it, and how far its pivot is from that.
			engine::ecs::Entity Lead{};
			engine::core::Vector3 Offset{};
			// Where it was when it was placed.
			engine::core::Vector3 Pivot{};
			bool Touched = false;
		};
		std::vector<Subtree> Subtrees;
		std::vector<uint32_t> FreeSubtrees;
		std::vector<uint32_t> Touched;
		// The group each lead moves.
		std::unordered_map<uint64_t, uint32_t> Movers;
		engine::scene::StreamingExceptions Exceptions;
		std::vector<engine::ecs::Entity> Changed;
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
