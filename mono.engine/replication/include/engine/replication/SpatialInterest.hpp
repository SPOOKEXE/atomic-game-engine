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

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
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
		// The cell it is in. One that is not valid is sent to everybody.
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
		// Its position in the group list. A number that names no group is kept as
		// it is, and the entity is sent to everybody.
		uint32_t Group = 0;
	};

	// Which group each entity is in, for a world that changes a little at a time.
	//
	// Sorted by entity, with what has come since in a short list of its own that is
	// merged in when it has grown to a share of the whole. So one new entity costs
	// the same in a small world and in a large one.
	class SpatialRows {
	  public:
		// Replaces every row. Each entity once, in any order.
		void Assign(std::vector<SpatialRow> rows);

		// The group an entity is in, or nothing when it has no row.
		std::optional<uint32_t> Find(uint64_t entity) const;

		// Puts an entity in a group.
		void Set(uint64_t entity, uint32_t group);

		// Takes an entity's row away, if it has one.
		void Erase(uint64_t entity);

		// Calls `body` with the position and the group of every entity that has a
		// row. Safe on any thread while no row changes.
		//
		// @param sorted Entities in rising order.
		template <class Body> void Match(std::span<const ecs::Entity> sorted, Body &&body) const {
			Walk(Settled, sorted, body);
			if (!Fresh.empty()) Walk(Fresh, sorted, body);
		}

	  private:
		// A row that was taken away and is dropped with the next merge.
		static constexpr uint32_t GONE = std::numeric_limits<uint32_t>::max();

		// Who asks asks for nearly every row of the settled ones, so the next row is
		// almost always the one.
		template <class Body>
		static void
		Walk(const std::vector<SpatialRow> &rows, std::span<const ecs::Entity> sorted, Body &&body) {
			const SpatialRow *row = rows.data();
			const SpatialRow *const end = row + rows.size();
			for (size_t index = 0; index < sorted.size(); index++) {
				const uint64_t entity = sorted[index].Id;
				if (row != end && row->Entity < entity && ++row != end && row->Entity < entity)
					row = std::lower_bound(row, end, entity, [](const SpatialRow &left, uint64_t id) {
						return left.Entity < id;
					});
				if (row == end) return;
				if (row->Entity == entity && row->Group != GONE) body(index, row->Group);
			}
		}

		std::vector<SpatialRow> Settled;
		// Entities `Settled` has no row for.
		std::vector<SpatialRow> Fresh;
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
		// @param rows  Each entity once, in any order.
		void Regroup(
			const world::CellSpace &space, std::vector<SpatialGroup> groups, std::vector<SpatialRow> rows
		);

		// Changes who owns which position and moves no group. The grid has to be the
		// same one.
		void Respace(const world::CellSpace &space);

		// Adds a group or replaces it. Numbers are the caller's, and are best kept
		// low and used again.
		void Put(uint32_t number, const SpatialGroup &group);

		// Takes a group away. Whatever still names it is sent to everybody.
		void Drop(uint32_t number);

		// Puts an entity in a group, or names none with a number no group has.
		void Join(ecs::Entity entity, uint32_t group) {
			Rows.Set(entity.Id, group);
		}

		// Forgets an entity.
		void Leave(ecs::Entity entity) {
			Rows.Erase(entity.Id);
		}

		// What an entity was joined to, or nothing when it has no row.
		std::optional<uint32_t> GroupOf(ecs::Entity entity) const {
			return Rows.Find(entity.Id);
		}

		// The cell a group is in now. One that is not valid when there is none.
		world::CellCoordinate HomeOf(uint32_t group) const {
			return group < Groups.size() ? Groups[group].Home : NO_CELL;
		}

		// Puts a group where it has moved to.
		//
		// One just past the edge of its cell stays in that cell, so something
		// standing on an edge is not sent and dropped in turns. Going into a group
		// region counts at once. A position no cell holds leaves it where it was.
		void Move(uint32_t group, const core::Vector3 &position);

		// Whether a group is one clients build for themselves.
		bool IsWithheld(uint32_t group) const {
			return group < Groups.size() && Groups[group].Withheld;
		}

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
			// Sorted, so cells that were all listed again can be found.
			std::vector<world::CellCoordinate> Held;
			// One byte per slot of `Cells`.
			std::vector<uint8_t> Seen;
			uint32_t Behind = 0;
			uint32_t Keeping = 0;
			float Scale = 1.0f;
		};

		static constexpr world::CellCoordinate NO_CELL{
			std::numeric_limits<int32_t>::max(),
			std::numeric_limits<int32_t>::max(),
			std::numeric_limits<int32_t>::max()
		};

		const ClientState *Find(ClientId client) const;
		// Counts a group into a cell and out of it. One that cannot have a cell is
		// sent to everybody, which is wrong only in being generous.
		uint32_t Occupy(const world::CellCoordinate &cell);
		void Vacate(uint32_t slot);
		// Writes down which cells a group touches, or that it touches its own only.
		void Reach(uint32_t group);

		SpatialPressure Pressure;
		world::CellSpace Space;
		std::vector<SpatialGroup> Groups;
		SpatialRows Rows;
		// The occupied cells, each in a slot it keeps while anything is in it, and
		// what the resolver reads. A slot nobody is in is in `Free`, or in `Emptied`
		// until the next `Freeze`, so one that fills again at once is still seen.
		std::vector<world::DeclaredCell> Cells;
		std::vector<uint32_t> GroupsIn;
		std::vector<uint32_t> Free;
		std::vector<uint32_t> Emptied;
		world::CellIndex Index;
		// The cells of groups that touch more than their own, and whose each is.
		std::vector<world::CellReach> Reaches;
		std::vector<uint32_t> ReachGroups;
		std::vector<uint32_t> ReachOf;
		// The slot of each group's cell.
		std::vector<uint32_t> CellOf;
		std::map<uint32_t, ClientState> Clients;
		world::CellDemandResolver Resolver;
		std::vector<world::CellDemand> Wanted;
		std::vector<world::DirectDemand> Direct;
		std::vector<world::InterestSource> Scaled;
		SpatialInterestCounters Counted;
	};
}
