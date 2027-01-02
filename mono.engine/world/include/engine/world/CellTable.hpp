#pragma once

// Which shard of a distributed world owns which cell.
//
// A distributed world is several ordinary worlds, its shards. Each has its own
// store and simulates the cells it owns. Shard zero is the home shard and has the
// world's own name, the others are `Town~1`, `Town~2` and so on.
//
// **Only the driver writes a table.** It starts as a fixed split along one axis,
// with every group region whole on the side its centre is on, and every cell that
// was moved since is listed with its new owner. A move raises
// the cell's epoch and the table's revision, so a message about an older owner can
// be told from a current one. Hosts are given a copy with the tick that needs it.
//
// @tier L4 · shared

#include <engine/core/Name.hpp>
#include <engine/world/CellGrid.hpp>
#include <engine/world/CellSpace.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace engine::core {
	class ByteReader;
	class ByteWriter;
}

namespace engine::world {

	namespace cell_table_limits {
		// Shards one world may have.
		inline constexpr uint32_t SHARDS = 64;
		// Units that are not where the split put them. A whole table then fits in
		// one tick command.
		inline constexpr size_t MOVED = 32'768;
	}

	// What is owned and moves as a whole: one cell of the grid, or a group region's
	// own (`GroupCell`).
	using CellUnit = CellCoordinate;

	// Where a world is cut before anything has moved.
	struct CellSplit {
		// The axis the cuts are on: 0 for X, 1 for Y, 2 for Z.
		uint8_t Axis = 0;
		// The first cell of each shard after the home shard, going up. One cut
		// makes two shards.
		std::vector<int32_t> Cuts;

		bool operator==(const CellSplit &) const = default;
	};

	// Reads what an operator writes: `x:0`, or `z:-4,12`.
	std::optional<CellSplit> ParseCellSplit(std::string_view text);

	// Who owns a unit, and how often that has changed.
	struct CellOwner {
		uint32_t Shard = 0;
		uint64_t Epoch = 0;

		bool operator==(const CellOwner &) const = default;
	};

	// What `CellTable::Move` did.
	enum class CellMove : uint8_t {
		Moved,
		// The unit has another epoch than the caller thinks, so the caller decided
		// from an old table.
		Stale,
		// No such shard, or the shard has it already.
		Refused,
		// Too many units are away from where the split put them.
		Full,
	};

	// One world's cells and their owners.
	class CellTable {
	  public:
		CellTable() = default;

		// @return Nothing when the name or the split is not valid.
		static std::optional<CellTable> Create(core::Name world, const CellSplit &split);

		// The world, which is also the name of its home shard.
		core::Name World() const {
			return World_;
		}

		uint32_t ShardCount() const {
			return static_cast<uint32_t>(Split_.Cuts.size()) + 1;
		}

		// Raised by every change. Starts at one, so zero is no table.
		uint64_t Revision() const {
			return Revision_;
		}

		// The world that is one shard, or an invalid name past the last one.
		core::Name NameOf(uint32_t shard) const;

		// The shard a world is, or nothing when it is none of this table's.
		std::optional<uint32_t> ShardOf(core::Name world) const;
		// The same for a name as another process wrote it. A `core::Name` is kept for ever,
		// so none is made of text from outside.
		std::optional<uint32_t> ShardNamed(std::string_view world) const;

		// Gives every group of the world a shard: the one its centre is in. Once,
		// before the table is handed out, so a group stays where it is put when a
		// script moves its region.
		//
		// @return False for a table that was changed already.
		bool PlaceGroups(const CellSpace &space);

		// Who owns a unit. Every cell has an owner, with or without contents. A
		// group that was never placed is the home shard's.
		CellOwner OwnerOf(const CellUnit &unit) const;

		// The same in one world, where a group that was made since has the owner of
		// the place its centre is at.
		CellOwner OwnerOf(const CellUnit &unit, const CellSpace &space) const;

		// Whether a unit was placed or moved by itself, so its owner is not only a
		// matter of where it is.
		bool Names(const CellUnit &unit) const {
			return HomeOf(unit) != nullptr || MovedEntryOf(unit) != nullptr;
		}

		// Metres from a place to the nearest unit of a shard. It counts what the split
		// gave that shard, so it may be too small where units have moved away, and is
		// never too large.
		float DistanceTo(const core::Vector3 &position, const CellSpace &space, uint32_t shard) const;

		// Whether any unit of one shard may be within `metres` of one of another.
		bool AreNear(uint32_t left, uint32_t right, const CellSpace &space, float metres) const;

		// Gives a unit to another shard.
		//
		// @param unit     The unit.
		// @param expected The epoch the caller saw.
		// @param shard    The new owner.
		CellMove Move(const CellUnit &unit, uint64_t expected, uint32_t shard);

		void Write(core::ByteWriter &writer) const;

		// @return Nothing for bytes that no table writes.
		static std::optional<CellTable> Read(core::ByteReader &reader);

		bool operator==(const CellTable &) const = default;

	  private:
		struct Entry {
			CellUnit Unit;
			CellOwner Owner;
			bool operator==(const Entry &) const = default;
		};

		struct GroupHome {
			CellUnit Unit;
			uint32_t Shard = 0;
			bool operator==(const GroupHome &) const = default;
		};

		const GroupHome *HomeOf(const CellUnit &group) const;
		const Entry *MovedEntryOf(const CellUnit &unit) const;
		uint32_t SplitOwnerOf(const CellUnit &unit) const;

		core::Name World_;
		CellSplit Split_;
		uint64_t Revision_ = 0;
		// Where the split put each group, by coordinate.
		std::vector<GroupHome> Groups_;
		// Units that have moved, by coordinate.
		std::vector<Entry> Moved_;
	};

	// The world a shard is part of: `Town` for `Town~1`, and the name itself for a
	// world that is not one.
	std::string_view ShardedWorldOf(std::string_view world);
}
