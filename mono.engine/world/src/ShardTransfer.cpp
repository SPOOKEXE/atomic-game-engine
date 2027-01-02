#include <engine/core/Bytes.hpp>
#include <engine/ecs/SparseSet.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/world/CellTable.hpp>
#include <engine/world/ShardTransfer.hpp>
#include <engine/world/TickExchange.hpp>

#include <algorithm>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace engine::world {

	namespace {
		// Whether a list names each of its instances once, in the range an authority
		// mints from.
		bool AreHandles(std::span<const uint64_t> handles, size_t most) {
			if (handles.empty() || handles.size() > most) return false;
			std::unordered_set<uint64_t> seen;
			return std::all_of(handles.begin(), handles.end(), [&](uint64_t handle) {
				const ecs::Entity entity{handle};
				return entity != ecs::NULL_ENTITY && !ecs::Store::IsPredicted(entity) &&
					   seen.insert(handle).second;
			});
		}

		void WriteHandles(core::ByteWriter &writer, std::span<const uint64_t> handles) {
			writer.WriteUInt32(static_cast<uint32_t>(handles.size()));
			for (const uint64_t handle : handles)
				writer.WriteUInt64(handle);
		}
		bool ReadHandles(core::ByteReader &reader, std::vector<uint64_t> &handles) {
			const uint32_t count = reader.ReadUInt32();
			if (reader.Failed() || count > reader.Remaining() / sizeof(uint64_t)) return false;
			handles.resize(count);
			for (uint64_t &handle : handles)
				handle = reader.ReadUInt64();
			return !reader.Failed();
		}
		void WriteSet(core::ByteWriter &writer, std::span<const std::byte> payload) {
			writer.WriteUInt32(static_cast<uint32_t>(payload.size()));
			writer.WriteRaw(payload.data(), payload.size());
		}
		bool ReadPayload(core::ByteReader &reader, std::vector<std::byte> &payload) {
			const uint32_t bytes = reader.ReadUInt32();
			if (reader.Failed() || bytes > shard_transfer_limits::BYTES || bytes > reader.Remaining())
				return false;
			payload.resize(bytes);
			return reader.ReadRaw(payload.data(), bytes);
		}
	}

	void ShardTransferLog::Raise(std::vector<uint64_t> &marks, uint32_t shard, uint64_t value) {
		if (shard >= marks.size()) marks.resize(shard + 1, 0);
		marks[shard] = std::max(marks[shard], value);
	}

	void ShardTransferLog::GrantBlock(uint32_t block, uint32_t shard) {
		if (block >= Blocks.size()) Blocks.resize(block + 1);
		Blocks[block] = shard;
	}

	std::optional<uint32_t> ShardTransferLog::OwnerOf(uint64_t handle) const {
		if (const auto known = Owners.find(handle); known != Owners.end()) return known->second;
		const uint32_t block = ecs::Store::HandleBlockOf(ecs::Entity{handle});
		return block < Blocks.size() ? Blocks[block] : std::nullopt;
	}

	void ShardTransferLog::SetLoaded(std::vector<LoadedInstance> loaded) {
		std::ranges::sort(loaded, {}, &LoadedInstance::Handle);
		Loaded = std::move(loaded);
	}

	bool ShardTransferLog::MayHaveLoaded(uint32_t shard, uint64_t handle) const {
		if (!Loaded) return true;
		const auto known = std::ranges::lower_bound(*Loaded, handle, {}, &LoadedInstance::Handle);
		if (known == Loaded->end() || known->Handle != handle) return shard == 0;
		return known->Shard == shard || Given.contains({known->Unit, shard});
	}

	ShardVerdict ShardTransferLog::Admit(uint32_t from, ShardOffer &&offer) {
		if (offer.To == from || offer.To >= cell_table_limits::SHARDS || offer.Payload.empty() ||
			offer.Payload.size() > shard_transfer_limits::BYTES ||
			!AreHandles(offer.Handles, shard_transfer_limits::HANDLES))
			return ShardVerdict::Refused;
		Entry entry;
		entry.From = from;
		entry.To = offer.To;
		entry.Handles = std::move(offer.Handles);
		entry.Payload = std::move(offer.Payload);
		return Append(std::move(entry));
	}

	ShardVerdict ShardTransferLog::AdmitCell(
		uint32_t from,
		uint32_t to,
		const CellUnit &unit,
		uint64_t move,
		uint64_t revision,
		std::vector<uint64_t> handles,
		std::vector<std::byte> payload
	) {
		if (to == from || to >= cell_table_limits::SHARDS || move == 0 || payload.empty() ||
			payload.size() > cell_move_limits::BYTES ||
			(!handles.empty() && !AreHandles(handles, cell_move_limits::INSTANCES)))
			return ShardVerdict::Refused;
		if (HoldsCell()) return ShardVerdict::Full;
		Entry entry;
		entry.From = from;
		entry.To = to;
		entry.Handles = std::move(handles);
		entry.Payload = std::move(payload);
		entry.Cell = unit;
		entry.Move = move;
		entry.Revision = revision;
		return Append(std::move(entry));
	}

	bool ShardTransferLog::HoldsCell() const {
		return std::ranges::any_of(Kept, [](const Entry &entry) { return entry.Cell.has_value(); });
	}

	std::optional<ShardTransferLog::DueCell> ShardTransferLog::CellDue(uint32_t shard, uint64_t after) const {
		const auto next = std::ranges::find_if(Kept, [&](const Entry &entry) {
			return entry.Sequence > after && (entry.From == shard || entry.To == shard);
		});
		if (next == Kept.end() || !next->Cell || next->To != shard) return std::nullopt;
		return DueCell{*next->Cell, next->Move, next->Payload};
	}

	ShardVerdict ShardTransferLog::Append(Entry &&entry) {
		size_t fresh = 0;
		for (const uint64_t handle : entry.Handles) {
			const bool loaded = ecs::Store::HandleBlockOf(ecs::Entity{handle}) == 0;
			const std::optional<uint32_t> owner = OwnerOf(handle);
			if (owner ? *owner != entry.From : !loaded || !MayHaveLoaded(entry.From, handle))
				return ShardVerdict::Refused;
			fresh += Owners.contains(handle) ? 0 : 1;
		}
		entry.Sequence = Next;
		if (HeldBytes + SizeOf(entry) > ByteLimit || Owners.size() + fresh > TrackedLimit)
			return ShardVerdict::Full;
		for (const uint64_t handle : entry.Handles)
			Owners[handle] = entry.To;
		Raise(Newest, entry.From, Next);
		Raise(Newest, entry.To, Next);
		HeldBytes += SizeOf(entry);
		if (entry.Cell) Given.emplace(*entry.Cell, entry.To);
		Kept.push_back(std::move(entry));
		Next++;
		return ShardVerdict::Accepted;
	}

	bool ShardTransferLog::Collect(
		uint32_t shard,
		std::string_view world,
		uint64_t after,
		size_t bytes,
		std::vector<ShardTransfer> &out,
		uint64_t staged
	) const {
		const auto sizeOf = [](size_t handles, size_t payload) {
			return handles * sizeof(uint64_t) + payload + 128;
		};
		size_t used = 0;
		for (const ShardTransfer &before : out)
			used += sizeOf(before.Handles.size(), before.Payload.size());
		const auto first =
			std::upper_bound(Kept.begin(), Kept.end(), after, [](uint64_t sequence, const Entry &entry) {
				return sequence < entry.Sequence;
			});
		for (auto entry = first; entry != Kept.end(); ++entry) {
			if (entry->From != shard && entry->To != shard) continue;
			const bool arriving = entry->To == shard;
			const bool cell = entry->Cell.has_value();
			if (cell && arriving && entry->Move != staged) return false;
			const size_t size = cell && arriving
									? sizeOf(0, 0)
									: sizeOf(entry->Handles.size(), arriving ? entry->Payload.size() : 0);
			if (used != 0 && (used + size > bytes || out.size() >= MAXIMUM_TICK_EXCHANGE_MESSAGES))
				return false;
			used += size;
			ShardTransfer &told = out.emplace_back();
			told.World = world;
			told.Sequence = entry->Sequence;
			told.Arriving = arriving;
			told.Cell = entry->Cell;
			told.Move = entry->Move;
			told.Revision = entry->Revision;
			// What comes with a cell is in the bytes that are there already.
			if (cell && arriving) continue;
			told.Handles = entry->Handles;
			if (arriving) told.Payload = entry->Payload;
		}
		return true;
	}

	std::vector<ShardTransfer> ShardTransferLog::Rebuild(uint32_t shard, std::string_view world) {
		const uint64_t dropped = shard < Dropped.size() ? Dropped[shard] : 0;
		std::unordered_set<uint64_t> coming;
		for (const Entry &entry : Kept)
			if (entry.To == shard && entry.Sequence > dropped)
				coming.insert(entry.Handles.begin(), entry.Handles.end());
		std::vector<uint64_t> gone;
		std::erase_if(Owners, [&](const auto &known) {
			const bool loaded = ecs::Store::HandleBlockOf(ecs::Entity{known.first}) == 0;
			if (known.second != shard) {
				if (loaded) gone.push_back(known.first);
				return false;
			}
			// It went down with the shard, unless the log still brings it.
			return !coming.contains(known.first);
		});
		std::sort(gone.begin(), gone.end());

		constexpr size_t PIECE = 65'536;
		std::vector<ShardTransfer> pieces;
		size_t at = 0;
		do {
			const size_t end = std::min(at + PIECE, gone.size());
			ShardTransfer &piece = pieces.emplace_back();
			piece.World = world;
			piece.Handles.assign(
				gone.begin() + static_cast<std::ptrdiff_t>(at),
				gone.begin() + static_cast<std::ptrdiff_t>(end)
			);
			at = end;
		} while (at < gone.size());
		pieces.back().Sequence = dropped;
		return pieces;
	}

	void ShardTransferLog::Prune(std::span<const uint64_t> kept) {
		const auto covered = [&](uint32_t shard, uint64_t sequence) {
			return shard < kept.size() && kept[shard] >= sequence;
		};
		std::erase_if(Kept, [&](const Entry &entry) {
			if (!covered(entry.From, entry.Sequence) || !covered(entry.To, entry.Sequence)) return false;
			Raise(Dropped, entry.From, entry.Sequence);
			Raise(Dropped, entry.To, entry.Sequence);
			HeldBytes -= SizeOf(entry);
			return true;
		});
	}

	bool WriteShardOffers(core::ByteWriter &writer, std::span<const ShardOffer> offers) {
		if (offers.size() > MAXIMUM_TICK_EXCHANGE_MESSAGES) return false;
		writer.WriteUInt32(static_cast<uint32_t>(offers.size()));
		for (const ShardOffer &offer : offers) {
			writer.WriteString(offer.World);
			writer.WriteUInt32(offer.To);
			WriteHandles(writer, offer.Handles);
			WriteSet(writer, offer.Payload);
		}
		return writer.Size() <= MAXIMUM_TICK_EXCHANGE_BYTES;
	}

	bool ReadShardOffers(core::ByteReader &reader, std::vector<ShardOffer> &out) {
		const uint32_t count = reader.ReadUInt32();
		if (reader.Failed() || count > MAXIMUM_TICK_EXCHANGE_MESSAGES) return false;
		std::vector<ShardOffer> read(count);
		for (ShardOffer &offer : read) {
			offer.World = reader.ReadString();
			offer.To = reader.ReadUInt32();
			if (offer.World.empty() || !ReadHandles(reader, offer.Handles) ||
				!ReadPayload(reader, offer.Payload))
				return false;
		}
		out = std::move(read);
		return true;
	}

	bool WriteShardTransfers(core::ByteWriter &writer, std::span<const ShardTransfer> transfers) {
		if (transfers.size() > MAXIMUM_TICK_EXCHANGE_MESSAGES) return false;
		writer.WriteUInt32(static_cast<uint32_t>(transfers.size()));
		for (const ShardTransfer &transfer : transfers) {
			writer.WriteString(transfer.World);
			writer.WriteUInt64(transfer.Sequence);
			writer.WriteUInt8((transfer.Arriving ? 1 : 0) | (transfer.Cell ? 2 : 0));
			if (transfer.Cell) {
				writer.WriteInt32(transfer.Cell->X);
				writer.WriteInt32(transfer.Cell->Y);
				writer.WriteInt32(transfer.Cell->Z);
				writer.WriteUInt64(transfer.Move);
				writer.WriteUInt64(transfer.Revision);
			}
			WriteHandles(writer, transfer.Handles);
			WriteSet(writer, transfer.Payload);
		}
		return writer.Size() <= MAXIMUM_TICK_EXCHANGE_BYTES;
	}

	bool ReadShardTransfers(core::ByteReader &reader, std::vector<ShardTransfer> &out) {
		const uint32_t count = reader.ReadUInt32();
		if (reader.Failed() || count > MAXIMUM_TICK_EXCHANGE_MESSAGES) return false;
		std::vector<ShardTransfer> read(count);
		for (ShardTransfer &transfer : read) {
			transfer.World = reader.ReadString();
			transfer.Sequence = reader.ReadUInt64();
			const uint8_t kind = reader.ReadUInt8();
			transfer.Arriving = (kind & 1) != 0;
			if ((kind & 2) != 0) {
				CellUnit unit;
				unit.X = reader.ReadInt32();
				unit.Y = reader.ReadInt32();
				unit.Z = reader.ReadInt32();
				transfer.Cell = unit;
				transfer.Move = reader.ReadUInt64();
				transfer.Revision = reader.ReadUInt64();
				if (!IsValid(unit) || transfer.Move == 0) return false;
			}
			if (kind > 3 || transfer.World.empty() || !ReadHandles(reader, transfer.Handles) ||
				!ReadPayload(reader, transfer.Payload))
				return false;
			const bool brings = transfer.Arriving && !transfer.Cell;
			if (brings ? !AreHandles(transfer.Handles, shard_transfer_limits::HANDLES) ||
							 transfer.Payload.empty()
					   : !transfer.Payload.empty())
				return false;
		}
		out = std::move(read);
		return true;
	}
}
