#pragma once

// Which parts of a world each client is near enough to be sent.
//
// The host groups entities, one group for each authored subtree or free moving
// thing, and says where each group is. Everything is settled by `Freeze`, once
// per publish on the world's thread; `Narrow` only reads, so every publishing
// lane may ask at once.
//
// This narrows a host's own answer and never widens it. Service scope and a
// player's private rows stay the host's business, and an entity in no group is
// left to them.
//
// @tier L12 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/world/CellDemand.hpp>
#include <engine/world/CellGrid.hpp>
#include <engine/world/CellSpace.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <span>
#include <vector>

namespace engine::replication {

	// How ranges give way when a link cannot carry what is in them.
	struct SpatialPressure {
		// Publishes in a row a client has to be behind before its range shrinks
		// one step.
		uint32_t ShrinkAfter = 20;
		// Publishes in a row it has to keep up before its range grows one step.
		uint32_t GrowAfter = 120;
		// What one step down multiplies the range by.
		float Step = 0.8f;
		// The smallest share of its range a client keeps.
		float Minimum = 0.25f;
	};

	// One group of entities that is sent or not sent as a whole.
	struct SpatialGroup {
		// The cell it is in.
		world::CellCoordinate Home;
		// Every cell it touches, when that is more than `Home`.
		world::CellSpan Reach;
		// Sent to nobody, because clients build it from a bundle.
		bool Withheld = false;
	};

	// One entity and the group it belongs to.
	struct SpatialRow {
		// The entity's handle.
		uint64_t Entity = 0;
		// Its position in the group list.
		uint32_t Group = 0;
	};

	// What the last `Freeze` settled, over every client.
	struct SpatialInterestCounters {
		// Cells holding at least one group.
		size_t OccupiedCells = 0;
		// Cells in a client's range, summed over clients.
		size_t HeldCells = 0;
		// Cells that came into and went out of a client's range.
		size_t Entered = 0;
		size_t Left = 0;
		// Clients whose range is shortened for their link.
		size_t Shortened = 0;
	};

	// Per-client spatial interest for one world.
	class SpatialInterest {
	  public:
		explicit SpatialInterest(SpatialPressure pressure = {}) : Pressure(pressure) {}

		// Replaces what is grouped and where. Clients keep the cells they have.
		//
		// @param space Who owns which position. A grid alone is one.
		// @param rows  Sorted by entity, once each. A row naming no group is
		//              treated as ungrouped.
		void Regroup(
			const world::CellSpace &space, std::vector<SpatialGroup> groups, std::vector<SpatialRow> rows
		);

		// Puts a group where it has moved to.
		//
		// One just past the edge of its cell stays in that cell, so something
		// standing on an edge is not sent and dropped in turns. Going into a group
		// region counts at once. A position no cell holds leaves it where it was.
		void Move(uint32_t group, const core::Vector3 &position);

		// Says what one client is near. Replaces what was said before and holds
		// until it is said again.
		//
		// @param sources Read and copied. A client with none is sent ungrouped
		//                entities only.
		// @param behind  Whether its link failed to carry the last publish.
		// @param holds   What regions ask for on its behalf, whatever its range.
		// @param own     An entity of the group that is the client itself, which it
		//                is sent wherever it is, or null.
		void Observe(
			ClientId client,
			std::span<const world::InterestSource> sources,
			bool behind,
			std::span<const world::CellHold> holds = {},
			ecs::Entity own = ecs::NULL_ENTITY
		);

		// Drops a client that left.
		void Forget(ClientId client);

		// Settles this publish. Nothing a client is sent changes before the next.
		void Freeze(uint64_t tick);

		// Clears `accepted` for every candidate out of a client's range.
		//
		// Safe from any number of threads between two calls of `Freeze`.
		//
		// @param candidates Sorted by entity.
		// @param accepted   What the host already allows, one byte each.
		void
		Narrow(ClientId client, std::span<const ecs::Entity> candidates, std::span<uint8_t> accepted) const;

		// The share of its range a client is getting, one when its link keeps up.
		float ScaleOf(ClientId client) const;

		// Whether a client's range holds a cell.
		bool Holds(ClientId client, const world::CellCoordinate &cell) const;

		// What the last `Freeze` settled.
		const SpatialInterestCounters &Counters() const {
			return Counted;
		}

	  private:
		struct ClientState {
			uint32_t Generation = 0;
			std::vector<world::InterestSource> Sources;
			std::vector<world::CellHold> Holds;
			ecs::Entity Own;
			// The group `Own` is in, settled by `Freeze`.
			uint32_t OwnGroup = std::numeric_limits<uint32_t>::max();
			// Sorted, so a cell list that changed under it can be read again.
			std::vector<world::CellCoordinate> Held;
			// One byte per cell of `Cells`.
			std::vector<uint8_t> Seen;
			uint32_t Behind = 0;
			uint32_t Keeping = 0;
			float Scale = 1.0f;
		};

		const ClientState *Find(ClientId client) const;
		// Whether a group may be put in a cell. One that may not is sent to
		// everybody, which is wrong only in being generous.
		bool HasRoomFor(const world::CellCoordinate &cell) const;
		void Occupy(const world::CellCoordinate &cell);
		void Vacate(const world::CellCoordinate &cell);
		void ListCells();

		SpatialPressure Pressure;
		world::CellSpace Space;
		std::vector<SpatialGroup> Groups;
		std::vector<SpatialRow> Rows;
		// Groups in each cell.
		std::map<world::CellCoordinate, uint32_t> Occupied;
		bool CellsMoved = true;
		// The occupied cells in coordinate order, and what the resolver reads.
		std::vector<world::DeclaredCell> Cells;
		world::CellIndex Index;
		std::vector<world::CellReach> Reaches;
		// The cell of each group.
		std::vector<uint32_t> CellOf;
		std::map<uint32_t, ClientState> Clients;
		world::CellDemandResolver Resolver;
		std::vector<world::CellDemand> Wanted;
		std::vector<world::DirectDemand> Direct;
		std::vector<world::InterestSource> Scaled;
		SpatialInterestCounters Counted;
	};
}
