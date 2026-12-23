#pragma once

// Which cell a shard that costs too much gives to a neighbour.
//
// The third policy beside `Lifecycle.hpp` and `Placement.hpp`: costs in, at most one
// move out. **The decision, not the move.** `Driver` hands it what the shards report
// and orders the move from `CellMover`.
//
// A cell only goes when its shard has been over budget for a while, and only to a
// shard next to it that is well below budget even with the cell. Then it stays there
// for minutes. So a crowd that walks to and fro over a border moves nothing back.
//
// @tier L4 · shared

#include <engine/world/CellTable.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace engine::core {
	class ByteReader;
	class ByteWriter;
}

namespace engine::world {

	namespace cell_balance_limits {
		// Cells one shard reports. It names those that cost most.
		inline constexpr size_t CELLS = 256;
		// Ticks between two reports, which each cover all ticks in between.
		inline constexpr uint64_t REPORT_TICKS = 60;
	}

	// When a shard costs too much, and when one of its cells may go.
	struct CellBalanceSettings {
		// What the ticks of a shard may cost on average, in milliseconds. Zero moves
		// nothing.
		float BudgetMilliseconds = 0.0f;
		// The part of that a shard may cost after it was given a cell.
		float Room = 0.75f;
		// Cells below this part of the budget are not worth a move.
		float Worth = 0.02f;
		// Ticks a shard has to be over budget before it gives a cell away.
		uint64_t OverTicks = 600;
		// Ticks a cell stays where it was put.
		uint64_t HoldTicks = 18'000;
	};

	// What one cell costs its shard.
	struct CellLoad {
		CellUnit Unit;
		// Its part of the shard's tick.
		float Milliseconds = 0.0f;
		uint32_t Players = 0;
		// Whether all that is in it rests now.
		bool Resting = false;
		// The shards that own a cell next to it, one bit each.
		uint64_t Beside = 0;

		bool operator==(const CellLoad &) const = default;
	};

	// What one shard costs, as it reports it.
	struct ShardLoad {
		// The shard's own world.
		std::string World;
		// The average of its ticks since the report before.
		float Milliseconds = 0.0f;
		// Only cells at its border, because no other one can go.
		std::vector<CellLoad> Cells;

		bool operator==(const ShardLoad &) const = default;
	};

	// What is remembered from one report to the next.
	struct CellBalanceState {
		// For each shard, since which tick it is over budget. Zero while it is not.
		std::vector<uint64_t> OverSince;
		// Cells that were moved, and when.
		std::vector<std::pair<CellUnit, uint64_t>> Moved;
	};

	// One cell to move, from the shard that has it to a neighbour with room.
	struct CellBalanceMove {
		CellUnit Unit;
		uint32_t From = 0;
		uint32_t To = 0;

		bool operator==(const CellBalanceMove &) const = default;
	};

	// Notes who is over budget, and forgets moves that are long ago.
	//
	// @param loads One for each shard of the table, in its order. One that said nothing
	//              has no name.
	void NoteLoads(
		CellBalanceState &state,
		const CellBalanceSettings &settings,
		std::span<const ShardLoad> loads,
		uint64_t tick
	);

	// Picks the cell to move, if any.
	//
	// The shard that is most over budget gives. A cell that rests now is preferred,
	// because nobody sees it go, then the one that costs most. It goes to the cheapest
	// of the shards beside it. Equal choices are settled by the numbers of cells and
	// shards, so the same reports always give the same move.
	std::optional<CellBalanceMove> DecideCellMove(
		const CellTable &table,
		const CellBalanceSettings &settings,
		const CellBalanceState &state,
		std::span<const ShardLoad> loads,
		uint64_t tick
	);

	// Remembers that a move was ordered. Both shards then have to be measured anew.
	void NoteMove(CellBalanceState &state, const CellBalanceMove &move, uint64_t tick);

	// Bounded codecs. A read that fails leaves `out` alone.
	bool WriteShardLoads(core::ByteWriter &writer, std::span<const ShardLoad> loads);
	bool ReadShardLoads(core::ByteReader &reader, std::vector<ShardLoad> &out);
}
