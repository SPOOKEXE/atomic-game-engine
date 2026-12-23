#pragma once

// What goes from one shard of a distributed world to another, and the log the
// driver keeps of it.
//
// A transfer is a sealed set of instances. The shard that has it takes it out of
// its world at the end of a tick and offers the bytes with its answer. **The log
// entry is the decision**: before it the source owns the set, after it the
// destination does. Both are told ahead of the next tick, so no tick runs with the
// set in two shards or in none. A shard that comes back from a checkpoint is given
// every entry that is newer than that checkpoint, in order, before it ticks.
//
// @tier L4 · shared

#include <engine/ecs/Entity.hpp>
#include <engine/world/CellBalance.hpp>
#include <engine/world/CellMover.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::core {
	class ByteReader;
	class ByteWriter;
}

namespace engine::ecs {
	class Store;
}

namespace engine::world {

	namespace shard_transfer_limits {
		// Instances in one set.
		inline constexpr size_t HANDLES = 4'096;
		// Sealed bytes of one set.
		inline constexpr size_t BYTES = 512 * 1024;
		// Sets one shard may offer in a tick, and the bytes one host may.
		inline constexpr size_t OFFERS = 64;
		inline constexpr size_t OFFER_BYTES = 768 * 1024;
		// Bytes the log may hold for the shards of one world.
		inline constexpr size_t LOG_BYTES = 64 * 1024 * 1024;
		// Handles the driver keeps an owner for.
		inline constexpr size_t TRACKED = 1'000'000;
	}

	// A set a shard has sealed and wants another one to have.
	struct ShardOffer {
		// The shard that offers it. Checked against the grant it is sent under.
		std::string World;
		// The shard that is to have it.
		uint32_t To = 0;
		// Every instance in it. The first one names the set.
		std::vector<uint64_t> Handles;
		std::vector<std::byte> Payload;

		bool operator==(const ShardOffer &) const = default;
	};

	// One log entry as one of its two shards is told of it.
	struct ShardTransfer {
		// The shard this is for.
		std::string World;
		// Its place in the log. A shard skips what it has taken in already. Zero for
		// a piece of `ShardTransferLog::Rebuild`, which is never skipped.
		uint64_t Sequence = 0;
		// Whether the set comes to this shard, or has left it.
		bool Arriving = false;
		std::vector<uint64_t> Handles;
		// The sealed set, for the shard it comes to.
		std::vector<std::byte> Payload;
		// A whole cell and not a set. Its bytes are staged at the shard it comes to
		// before the entry is, under this number.
		std::optional<CellUnit> Cell = std::nullopt;
		uint64_t Move = 0;
		// The revision of the cell table that gave it to its new shard.
		uint64_t Revision = 0;

		bool operator==(const ShardTransfer &) const = default;
	};

	// What a world does with transfers. The world layer moves the bytes and decides,
	// and the caller knows what is in them. Everything but `Check` runs between ticks
	// on the thread of the universe the store is in.
	struct ShardTransferCallbacks {
		// Seals what is to leave this shard, and appends it, within the limits above
		// and `bytes`, which has room for one set at least.
		std::function<void(ecs::Store &, size_t bytes, std::vector<ShardOffer> &)> Offer;
		// Puts back every sealed set nobody took.
		std::function<void(ecs::Store &)> Release;
		// Takes one entry in, and remembers its place in the log.
		//
		// @return False when the entry makes no sense here. The tick then fails.
		std::function<bool(ecs::Store &, const ShardTransfer &)> Take;
		// The place in the log of the last entry this world has taken in.
		std::function<uint64_t(const ecs::Store &)> Applied;
		// Whether a set can be read by a shard, and holds the handles it names. Asked
		// by the driver before it decides, so a decision can always be carried out.
		std::function<bool(const ShardOffer &)> Check;

		// Takes a cell out of this shard, once all of it rests, and writes it. Until
		// `ReleaseCell` or the entry of the log it does not come back. For a busy one it
		// first hands over the players in it.
		//
		// @param reason Written when the answer is not `Done`, for an operator.
		std::function<CellMoveState(
			ecs::Store &, const CellMoveCommand &, std::vector<std::byte> &bytes, std::string &reason
		)>
			SealCell;
		// Lets the cell that was sealed last come back.
		std::function<void(ecs::Store &)> ReleaseCell;
		// Whether a shard can read a cell. `ListCell` only names what is in it.
		std::function<bool(std::span<const std::byte>)> CheckCell;
		std::function<std::optional<std::vector<uint64_t>>(std::span<const std::byte>)> ListCell;

		// Says what each cell at the border costs, for a shard whose ticks cost this many
		// milliseconds. Without it nobody balances anything.
		std::function<void(ecs::Store &, float milliseconds, ShardLoad &)> Load;

		bool Valid() const {
			return Offer && Release && Take && Applied && Check;
		}
		bool MovesCells() const {
			return Valid() && SealCell && ReleaseCell && CheckCell && ListCell;
		}
	};

	// What became of an offer.
	enum class ShardVerdict : uint8_t {
		Accepted,
		// The sender does not own it, or it names what cannot be.
		Refused,
		// The log or the list of owners is full, so the set waits.
		Full,
	};

	// Something the world was loaded with that stood in a cell.
	struct LoadedInstance {
		uint64_t Handle = 0;
		// That cell, and the shard that had it then.
		CellUnit Unit;
		uint32_t Shard = 0;
	};

	// The driver's record of what has gone from shard to shard in one world.
	class ShardTransferLog {
	  public:
		explicit ShardTransferLog(
			size_t bytes = shard_transfer_limits::LOG_BYTES, size_t tracked = shard_transfer_limits::TRACKED
		)
			: ByteLimit(bytes), TrackedLimit(tracked) {}

		// Says which shard mints from a block of handles from now on.
		void GrantBlock(uint32_t block, uint32_t shard);

		// Says what was loaded in which cell. Without it what was loaded is taken on the
		// word of the shard that offers it.
		void SetLoaded(std::vector<LoadedInstance> loaded);

		// Decides about one offer, and records it when it is taken.
		//
		// A handle belongs to the shard it last went to. One that never went anywhere
		// belongs to the shard that mints from its block, and what every shard loaded to
		// the one whose cell it was in, or the home shard's. See `SetLoaded`.
		ShardVerdict Admit(uint32_t from, ShardOffer &&offer);

		// The same for a whole cell. Its bytes are not counted with the others.
		//
		// @param handles  Every instance in it. None for a cell with nothing in it.
		// @param move     The number its bytes are staged under.
		// @param revision The revision of the table that names its new shard.
		ShardVerdict AdmitCell(
			uint32_t from,
			uint32_t to,
			const CellUnit &unit,
			uint64_t move,
			uint64_t revision,
			std::vector<uint64_t> handles,
			std::vector<std::byte> payload
		);

		// A cell a shard has to be sent before it can go on.
		struct DueCell {
			CellUnit Unit;
			uint64_t Move = 0;
			std::span<const std::byte> Bytes;
		};
		// The cell the next entry past `after` brings to `shard`, if it does.
		std::optional<DueCell> CellDue(uint32_t shard, uint64_t after) const;

		// Whether it holds a cell that both of its shards do not keep themselves yet.
		bool HoldsCell() const;

		// Appends the entries for `shard` past `after`, in order, while `out` stays
		// within `bytes` and the messages one tick command may have. It is always
		// given one when it is empty and there is any.
		//
		// @param staged The number of the cell that shard has staged. It stops at any
		//               other one that comes to it.
		// @return Whether that was all of them.
		bool Collect(
			uint32_t shard,
			std::string_view world,
			uint64_t after,
			size_t bytes,
			std::vector<ShardTransfer> &out,
			uint64_t staged = 0
		) const;

		// Whether an entry past `after` for `shard` was forgotten, so the log cannot
		// put that shard right any more.
		bool Forgotten(uint32_t shard, uint64_t after) const {
			return shard < Dropped.size() && Dropped[shard] > after;
		}

		// For a shard that starts from less than the log covers: everything it loads
		// that is another shard's by now, in pieces. The last piece carries the place
		// to go on from. What had come to it before that is lost with it.
		std::vector<ShardTransfer> Rebuild(uint32_t shard, std::string_view world);

		// Forgets the entries that both of their shards keep themselves.
		//
		// @param kept For each shard, the last entry it can never lose again.
		void Prune(std::span<const uint64_t> kept);

		// The last entry that concerns a shard.
		uint64_t LastFor(uint32_t shard) const {
			return shard < Newest.size() ? Newest[shard] : 0;
		}
		uint64_t Sequence() const {
			return Next - 1;
		}
		size_t Entries() const {
			return Kept.size();
		}
		size_t Bytes() const {
			return HeldBytes;
		}

	  private:
		struct Entry {
			uint64_t Sequence = 0;
			uint32_t From = 0;
			uint32_t To = 0;
			std::vector<uint64_t> Handles;
			std::vector<std::byte> Payload;
			std::optional<CellUnit> Cell;
			uint64_t Move = 0;
			uint64_t Revision = 0;
		};
		ShardVerdict Append(Entry &&entry);
		static size_t SizeOf(const Entry &entry) {
			if (entry.Cell) return entry.Handles.size() * sizeof(uint64_t) + sizeof(Entry);
			return entry.Payload.size() + entry.Handles.size() * sizeof(uint64_t) + sizeof(Entry);
		}
		std::optional<uint32_t> OwnerOf(uint64_t handle) const;
		// Whether a shard may have something that was loaded and never went anywhere. One
		// that was given the cell and starts from the file has what was in it.
		bool MayHaveLoaded(uint32_t shard, uint64_t handle) const;
		static void Raise(std::vector<uint64_t> &marks, uint32_t shard, uint64_t value);

		size_t ByteLimit;
		size_t TrackedLimit;
		uint64_t Next = 1;
		size_t HeldBytes = 0;
		std::vector<Entry> Kept;
		// Where each handle that went somewhere is now.
		std::unordered_map<uint64_t, uint32_t> Owners;
		// The shard that mints from each block, by block.
		std::vector<std::optional<uint32_t>> Blocks;
		// By handle, and the cells that went to another shard than had them then.
		std::optional<std::vector<LoadedInstance>> Loaded;
		std::set<std::pair<CellUnit, uint32_t>> Given;
		// For each shard, the newest entry of it, and the newest that was dropped.
		std::vector<uint64_t> Newest;
		std::vector<uint64_t> Dropped;
	};

	// Bounded codecs of the two messages. A read that fails leaves `out` alone.
	bool WriteShardOffers(core::ByteWriter &writer, std::span<const ShardOffer> offers);
	bool ReadShardOffers(core::ByteReader &reader, std::vector<ShardOffer> &out);
	bool WriteShardTransfers(core::ByteWriter &writer, std::span<const ShardTransfer> transfers);
	bool ReadShardTransfers(core::ByteReader &reader, std::vector<ShardTransfer> &out);
}
