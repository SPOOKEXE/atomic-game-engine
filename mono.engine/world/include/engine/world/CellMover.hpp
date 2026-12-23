#pragma once

// Gives a cell to another shard of its world while the world runs.
//
//     Check    the destination has room and runs
//     Seal     the source takes the cell out of its world, once all of it rests
//     Read     its bytes come to the driver, one piece a tick
//     Stage    and go to the destination, which checks them and publishes nothing
//     decide   the cell table and the transfer log are changed. **This decides**
//
// Before the decision the source has the cell, and gets it back when anything goes
// wrong. After it the destination has, and the log brings it to whichever process runs
// that shard, however often one dies. One cell of a world moves at a time. A client
// that looks at it misses it until the destination has it.
//
// `CellMover` is the driver's half and decides nothing by itself. `CellMoveShelf` is
// what one host keeps of it. All bytes cross in the Settle ahead of a tick.
//
// @tier L4 · shared

#include <engine/world/CellTable.hpp>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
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
	struct ShardTransferCallbacks;

	namespace cell_move_limits {
		inline constexpr size_t PIECE_BYTES = 256 * 1024;
		// Sealed bytes of one cell, and instances in it.
		inline constexpr size_t BYTES = 64 * 1024 * 1024;
		inline constexpr size_t INSTANCES = 65'536;
		// Orders that wait their turn, and finished ones that are remembered.
		inline constexpr size_t WAITING = 256;
		inline constexpr size_t REMEMBERED = 64;
		// Ticks from Check to the decision. Then the source has the cell back.
		inline constexpr uint64_t DEADLINE_TICKS = 1'800;
		// Times a cell is tried again when a host died or bytes did not match.
		inline constexpr int TRIES = 3;
	}

	enum class CellMoveOperation : uint8_t { Check, Seal, Read, Stage, Release };

	const char *Describe(CellMoveOperation operation);

	// What the driver asks one shard. Every one may be asked again.
	struct CellMoveCommand {
		std::string World;
		// The order it is for. Never one twice while the driver runs.
		uint64_t Move = 0;
		CellMoveOperation Operation = CellMoveOperation::Check;
		CellUnit Unit;
		// The size of the sealed cell, once that is known.
		uint64_t Bytes = 0;
		// Where the piece starts, for Read and Stage.
		uint64_t Offset = 0;
		// The piece, for Stage.
		std::vector<std::byte> Piece;
		// The shard it goes to, and whether it goes while somebody is in it.
		uint32_t To = 0;
		bool Busy = false;

		bool operator==(const CellMoveCommand &) const = default;
	};

	enum class CellMoveState : uint8_t {
		Done,
		// Not yet, so it is asked again next tick.
		Waiting,
		// Never.
		Refused,
	};

	// What a host says to one command.
	struct CellMoveAnswer {
		std::string World;
		uint64_t Move = 0;
		CellMoveOperation Operation = CellMoveOperation::Check;
		CellMoveState State = CellMoveState::Done;
		// Why not, for an operator.
		std::string Reason;
		// The size of the sealed cell, for Seal and Read, and what there is of it so
		// far, for Stage.
		uint64_t Bytes = 0;
		// Over all bytes up to here, for Read and Stage.
		uint64_t Hash = 0;
		// Where the piece starts, and the piece, for Read.
		uint64_t Offset = 0;
		std::vector<std::byte> Piece;

		bool operator==(const CellMoveAnswer &) const = default;
	};

	bool WriteCellMoves(core::ByteWriter &writer, std::span<const CellMoveCommand> commands);
	bool ReadCellMoves(core::ByteReader &reader, std::vector<CellMoveCommand> &out);
	bool WriteCellMoves(core::ByteWriter &writer, std::span<const CellMoveAnswer> answers);
	bool ReadCellMoves(core::ByteReader &reader, std::vector<CellMoveAnswer> &out);

	// FNV-1a, which goes on over the next piece from where it was.
	inline constexpr uint64_t CELL_HASH_SEED = 14'695'981'039'346'656'037ull;
	uint64_t HashCellBytes(uint64_t hash, std::span<const std::byte> bytes);

	// What a host has in memory of cells on their way: sealed ones that are read, and
	// staged ones that are not published.
	class CellMoveShelf {
	  public:
		// Carries one command out. The store is that shard's, between two ticks.
		CellMoveAnswer
		Answer(ecs::Store &store, const ShardTransferCallbacks &callbacks, const CellMoveCommand &command);

		// Hands over the cell staged under a number, or nothing when it is not whole.
		std::optional<std::vector<std::byte>> Take(std::string_view world, uint64_t move);

		// Drops what is kept for a shard that is not here any more.
		void Forget(std::string_view world);

	  private:
		struct Held {
			uint64_t Move = 0;
			std::vector<std::byte> Bytes;
			uint64_t Size = 0;
			// Over the first `Hashed` of them.
			uint64_t Hash = CELL_HASH_SEED;
			uint64_t Hashed = 0;
			bool Checked = false;
		};
		std::map<std::string, Held, std::less<>> Sealed;
		std::map<std::string, Held, std::less<>> Staged;
	};

	// The driver's list of cells to move in one world, and how far the first has got.
	class CellMover {
	  public:
		// One cell somebody asked to have moved.
		struct Order {
			uint64_t Number = 0;
			CellUnit Unit;
			uint32_t To = 0;
			// Whether it does not wait until nobody is near it.
			bool Busy = false;
		};
		// What became of an order.
		struct Outcome {
			Order Asked;
			uint32_t From = 0;
			bool Moved = false;
			std::string Reason;
			uint64_t Bytes = 0;
			// Ticks nobody had it in their world.
			uint64_t ClosedTicks = 0;
		};
		// A cell both shards are ready to pass over.
		struct Ready {
			Order Asked;
			uint32_t From = 0;
			uint64_t Epoch = 0;
			std::vector<std::byte> Bytes;
			uint64_t Hash = 0;
		};

		// Puts a cell on the list.
		//
		// @param busy Whether it goes while somebody is in it. They are handed over first.
		// @return Its number, or nothing with a reason.
		std::optional<uint64_t> Ask(
			const CellTable &table, const CellUnit &unit, uint32_t to, std::string &reason, bool busy = false
		);

		// Starts a tick.
		//
		// @param runs For each shard the grant it ticks under now, or zero for one that
		//             does not.
		// @param clear Whether the log has no cell in it any more, so another may go.
		void Tick(const CellTable &table, std::span<const uint64_t> runs, bool clear);

		// Appends what a shard is asked in this tick. It is asked once in each.
		void Commands(const CellTable &table, uint32_t shard, std::vector<CellMoveCommand> &out);

		void Hear(uint32_t shard, CellMoveAnswer &&answer);

		// The cell to decide about, at the end of a tick, once. `Decided` has to follow.
		std::optional<Ready> TakeReady();
		void Decided(const Ready &ready, bool moved, std::string reason);

		// Whether anything waits or is on its way.
		bool Idle() const {
			return Step == Stage::Idle && Tries == 0 && Waiting.empty();
		}
		const std::deque<Outcome> &Outcomes() const {
			return Finished;
		}
		const std::deque<Order> &Orders() const {
			return Waiting;
		}
		// The order on its way and the step it is in, or nothing.
		std::optional<std::pair<Order, CellMoveOperation>> Current() const;

	  private:
		enum class Stage : uint8_t { Idle, Checking, Sealing, Copying, Ready, Releasing };

		void Start(const CellTable &table, std::span<const uint64_t> runs);
		// Gives the cell back to its source, and tries the order again or ends it.
		void Abort(std::string reason, bool again);
		void Finish(bool moved, std::string reason);

		std::deque<Order> Waiting;
		std::deque<Outcome> Finished;
		uint64_t Next = 1;

		Stage Step = Stage::Idle;
		Order Asked;
		// The number its two shards know this try by.
		uint64_t Try = 0;
		int Tries = 0;
		uint32_t From = 0;
		uint64_t Epoch = 0;
		uint64_t FromRun = 0, ToRun = 0;
		uint64_t Ticks = 0;
		uint64_t ClosedAt = 0;
		std::vector<std::byte> Bytes;
		uint64_t Size = 0;
		uint64_t Hash = CELL_HASH_SEED;
		// What the destination has of it, and the hash of that.
		uint64_t Staged = 0;
		uint64_t StagedHash = CELL_HASH_SEED;
		// What the order ends with once the source has it back.
		std::string Failure;
		bool Again = false;
		// The shards that were asked in this tick.
		bool AskedFrom = false, AskedTo = false;
	};
}
