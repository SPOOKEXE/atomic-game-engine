#include <engine/core/Bytes.hpp>
#include <engine/world/CellBalance.hpp>

#include <algorithm>
#include <cmath>
#include <tuple>

namespace engine::world {

	static_assert(cell_table_limits::SHARDS <= 64, "CellLoad::Beside has one bit for each shard");

	void NoteLoads(
		CellBalanceState &state,
		const CellBalanceSettings &settings,
		std::span<const ShardLoad> loads,
		uint64_t tick
	) {
		state.OverSince.resize(loads.size(), 0);
		for (size_t shard = 0; shard < loads.size(); shard++) {
			const bool over = !loads[shard].World.empty() && settings.BudgetMilliseconds > 0.0f &&
							  loads[shard].Milliseconds > settings.BudgetMilliseconds;
			if (!over)
				state.OverSince[shard] = 0;
			else if (state.OverSince[shard] == 0)
				state.OverSince[shard] = std::max<uint64_t>(tick, 1);
		}
		std::erase_if(state.Moved, [&](const auto &moved) {
			return tick - moved.second >= settings.HoldTicks;
		});
	}

	std::optional<CellBalanceMove> DecideCellMove(
		const CellTable &table,
		const CellBalanceSettings &settings,
		const CellBalanceState &state,
		std::span<const ShardLoad> loads,
		uint64_t tick
	) {
		if (!(settings.BudgetMilliseconds > 0.0f) || loads.size() != table.ShardCount() ||
			state.OverSince.size() != loads.size())
			return std::nullopt;
		std::vector<uint32_t> givers;
		for (uint32_t shard = 0; shard < loads.size(); shard++)
			if (state.OverSince[shard] != 0 && tick - state.OverSince[shard] >= settings.OverTicks)
				givers.push_back(shard);
		std::ranges::stable_sort(givers, [&](uint32_t left, uint32_t right) {
			return loads[left].Milliseconds > loads[right].Milliseconds;
		});

		const float room = settings.BudgetMilliseconds * settings.Room;
		for (const uint32_t from : givers) {
			const CellLoad *best = nullptr;
			uint32_t to = 0;
			for (const CellLoad &cell : loads[from].Cells) {
				if (cell.Milliseconds < settings.BudgetMilliseconds * settings.Worth) continue;
				// Told before the table changed. It does not know a group made since.
				if ((!IsGroup(cell.Unit) || table.Names(cell.Unit)) && table.OwnerOf(cell.Unit).Shard != from)
					continue;
				if (std::ranges::any_of(state.Moved, [&](const auto &moved) {
						return moved.first == cell.Unit;
					}))
					continue;
				std::optional<uint32_t> taker;
				for (uint32_t shard = 0; shard < loads.size(); shard++) {
					if (shard == from || (cell.Beside >> shard & 1) == 0 || loads[shard].World.empty())
						continue;
					const float after = loads[shard].Milliseconds + cell.Milliseconds;
					// The second keeps two shards from handing the same load to and fro.
					if (after > room || after >= loads[from].Milliseconds) continue;
					if (!taker || loads[shard].Milliseconds < loads[*taker].Milliseconds) taker = shard;
				}
				if (!taker) continue;
				const auto rank = [](const CellLoad &load) {
					return std::tuple(!load.Resting, -load.Milliseconds, load.Players, load.Unit);
				};
				if (best != nullptr && !(rank(cell) < rank(*best))) continue;
				best = &cell;
				to = *taker;
			}
			if (best != nullptr) return CellBalanceMove{best->Unit, from, to};
		}
		return std::nullopt;
	}

	void NoteMove(CellBalanceState &state, const CellBalanceMove &move, uint64_t tick) {
		std::erase_if(state.Moved, [&](const auto &moved) { return moved.first == move.Unit; });
		state.Moved.emplace_back(move.Unit, tick);
		for (const uint32_t shard : {move.From, move.To})
			if (shard < state.OverSince.size()) state.OverSince[shard] = 0;
	}

	bool WriteShardLoads(core::ByteWriter &writer, std::span<const ShardLoad> loads) {
		if (loads.size() > cell_table_limits::SHARDS) return false;
		writer.WriteUInt32(static_cast<uint32_t>(loads.size()));
		for (const ShardLoad &load : loads) {
			if (load.Cells.size() > cell_balance_limits::CELLS) return false;
			writer.WriteString(load.World);
			writer.WriteFloat(load.Milliseconds);
			writer.WriteUInt32(static_cast<uint32_t>(load.Cells.size()));
			for (const CellLoad &cell : load.Cells) {
				writer.WriteInt32(cell.Unit.X);
				writer.WriteInt32(cell.Unit.Y);
				writer.WriteInt32(cell.Unit.Z);
				writer.WriteFloat(cell.Milliseconds);
				writer.WriteUInt32(cell.Players);
				writer.WriteUInt8(cell.Resting ? 1 : 0);
				writer.WriteUInt64(cell.Beside);
			}
		}
		return true;
	}

	bool ReadShardLoads(core::ByteReader &reader, std::vector<ShardLoad> &out) {
		const uint32_t count = reader.ReadUInt32();
		if (reader.Failed() || count > cell_table_limits::SHARDS) return false;
		const auto cost = [&](float &value) {
			value = reader.ReadFloat();
			return std::isfinite(value) && value >= 0.0f;
		};
		std::vector<ShardLoad> read(count);
		for (ShardLoad &load : read) {
			load.World = reader.ReadString();
			const bool valid = cost(load.Milliseconds);
			const uint32_t cells = reader.ReadUInt32();
			if (reader.Failed() || !valid || load.World.empty() || cells > cell_balance_limits::CELLS)
				return false;
			load.Cells.resize(cells);
			for (CellLoad &cell : load.Cells) {
				cell.Unit.X = reader.ReadInt32();
				cell.Unit.Y = reader.ReadInt32();
				cell.Unit.Z = reader.ReadInt32();
				const bool finite = cost(cell.Milliseconds);
				cell.Players = reader.ReadUInt32();
				const uint8_t resting = reader.ReadUInt8();
				cell.Resting = resting == 1;
				cell.Beside = reader.ReadUInt64();
				if (reader.Failed() || !finite || resting > 1 || !IsValid(cell.Unit)) return false;
			}
		}
		out = std::move(read);
		return true;
	}
}
