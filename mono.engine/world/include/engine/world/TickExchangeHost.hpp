#pragma once

#include <engine/core/Name.hpp>
#include <engine/world/CellTable.hpp>
#include <engine/world/ShardTransfer.hpp>
#include <engine/world/TickExchange.hpp>
#include <engine/world/World.hpp>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace engine::world {
	class Universe;
	// Maximum logical exchange rounds accepted in one driver frame.
	inline constexpr uint32_t MAXIMUM_HOST_EXCHANGE_ROUNDS = 1024;

	// Driver commands that advance one host-owned exchange frame.
	enum class TickExchangeOperation : uint8_t {
		Begin,
		Collect,
		Serve,
		Apply,
		BarrierCollect,
		BarrierResolve,
		BarrierApply,
		End,
		Cancel,
		// Opens the shards a tick names and gives them what came and went, ahead of
		// the Begin with the same frame.
		Settle
	};

	// One shard of a distributed world, as the Settle or Begin of a tick names it.
	struct ShardStamp {
		// The shard's own world, such as `Town~1`.
		std::string World;
		// Which grant of it this is. Never used twice, so a host that was replaced
		// and came back holds a number nobody asks for.
		uint64_t Run = 0;
		// The revision of the cell table the tick runs under.
		uint64_t Revision = 0;
		// The block of handles this grant mints from. Never one an earlier grant had,
		// because a dead run may have sent handles out that its successor never saw.
		uint32_t Block = 0;

		bool operator==(const ShardStamp &) const = default;
	};

	// What a host says about each shard it was asked to run.
	struct ShardAnswer {
		std::string World;
		uint64_t Run = 0;
		// What the shard loaded, as `ShardOpener` digested it. Every shard of a
		// world has to answer the same.
		uint64_t Authored = 0;
		// The last entry of the transfer log it has taken in.
		uint64_t Applied = 0;

		bool operator==(const ShardAnswer &) const = default;
	};

	// Makes a local world one shard of a table: drops what it does not own, closes
	// its borders and starts its scripts. Called on the driver thread between
	// ticks, the first time and whenever the table has changed.
	//
	// @param block The block of handles it mints from under this grant.
	// @return A digest of what was loaded, or nothing to refuse the shard.
	using ShardOpener = std::function<
		std::optional<uint64_t>(WorldId world, const CellTable &table, uint32_t shard, uint32_t block)>;

	// One driver-owned phase command. Frame is monotonic for this host link;
	// Round starts at zero. Only Serve carries requests and Apply carries replies.
	struct TickExchangeCommand {
		// Phase operation the host must execute.
		TickExchangeOperation Operation = TickExchangeOperation::Begin;
		// Monotonic driver frame number.
		uint64_t Frame = 0;
		// Zero-based round within Frame.
		uint32_t Round = 0;
		// Wall-frame duration charged to the exchange frame.
		float FrameSeconds = 0;
		// Every shard the host has to run, supplied only by Settle and Begin.
		std::vector<ShardStamp> Shards;
		// Encoded cell tables the host has not been given yet, with those.
		std::vector<std::vector<std::byte>> Tables;
		// What came to its shards and left them, supplied only by Settle.
		std::vector<ShardTransfer> Transfers;
		// What its shards have to do for a cell on its way, supplied only by Settle.
		std::vector<CellMoveCommand> Moves;
		// Requests supplied only for the Serve operation.
		std::vector<TickExchangeRequest> Requests;
		// Replies supplied only for the Apply operation.
		std::vector<TickExchangeReply> Replies;
		// Whether the shards are to say what they cost, only for End.
		bool Measure = false;
		// Opaque fixed-step records supplied only by BarrierResolve.
		std::vector<FixedStepBarrierRecord> BarrierRecords;
	};

	// Host result for one driver-owned exchange phase.
	struct TickExchangeResult {
		// Operation acknowledged by this result.
		TickExchangeOperation Operation = TickExchangeOperation::Begin;
		// Frame number copied from the command.
		uint64_t Frame = 0;
		// Round number copied from the command.
		uint32_t Round = 0;
		// Whether the operation was valid in the current host phase.
		bool Success = false;
		// Completed rounds at the end of this operation.
		uint32_t Rounds = 0;
		// One answer for each stamp of a Settle or Begin, in its order.
		std::vector<ShardAnswer> Shards;
		// What the host's shards want to hand over, returned only by End.
		std::vector<ShardOffer> Offers;
		// What they cost, returned only by an End that asked for it.
		std::vector<ShardLoad> Loads;
		// One answer for each of the `Moves` of a Settle, in their order.
		std::vector<CellMoveAnswer> Moves;
		// Requests collected during the Collect operation.
		std::vector<TickExchangeRequest> Requests;
		// Replies produced during the Serve operation.
		std::vector<TickExchangeReply> Replies;
		// Opaque fixed-step records returned only by BarrierCollect.
		std::vector<FixedStepBarrierRecord> BarrierRecords;
	};

	// Bounded, transactional control codecs. A command cannot decode as a result.
	// Encodes a driver command without permitting it to decode as a result.
	bool WriteTickExchangeControl(core::ByteWriter &writer, const TickExchangeCommand &command);
	// Decodes a complete driver command transactionally.
	bool ReadTickExchangeControl(core::ByteReader &reader, TickExchangeCommand &command);
	// Encodes a host result without permitting it to decode as a command.
	bool WriteTickExchangeControl(core::ByteWriter &writer, const TickExchangeResult &result);
	// Decodes a complete host result transactionally.
	bool ReadTickExchangeControl(core::ByteReader &reader, TickExchangeResult &result);

	// The render-independent host side of the phase handshake. The universe must
	// outlive this adapter. Driver ownership and destination routing are checked
	// outside it; all calls run on the universe's driver thread.
	class TickExchangeHost {
	  public:
		// Binds the adapter to the driver-thread universe it will advance.
		explicit TickExchangeHost(Universe &universe);
		// Cancels any incomplete exchange frame before releasing the adapter.
		~TickExchangeHost();
		TickExchangeHost(const TickExchangeHost &) = delete;
		TickExchangeHost &operator=(const TickExchangeHost &) = delete;
		// Applies one valid driver command and returns its phase result.
		//
		// @param clockSeconds What the worlds read as `os.clock()` in a frame this
		//                     begins. The time now, unless a recording says otherwise.
		TickExchangeResult
		Handle(const TickExchangeCommand &command, std::optional<double> clockSeconds = std::nullopt);
		// Cancels an open exchange frame after its driver disconnects.
		void Disconnect();
		// Installs the local halves of an opaque fixed-step barrier. Resolve
		// remains on the driver, which is the only owner of all worlds' records.
		void SetFixedStepBarrier(FixedStepBarrierCallbacks callbacks);
		// Installs what turns a world into a shard. Without one, a Begin that names
		// a shard is refused.
		void SetShardOpener(ShardOpener opener);
		// Installs what moves instances between shards. Without it nothing leaves one,
		// and a Settle that brings something is refused.
		void SetShardTransfers(ShardTransferCallbacks callbacks);

	  private:
		enum class Phase : uint8_t {
			Idle,
			Between,
			Collected,
			Served,
			Applied,
			BarrierCollected,
			BarrierResolved
		};
		// A shard this host runs, and the grant it runs it under.
		struct HeldShard {
			core::Name World;
			WorldId Id;
			uint64_t Run = 0;
			uint64_t Revision = 0;
			uint64_t Authored = 0;
			// What its ticks cost since it was last asked, and how many there were.
			double Milliseconds = 0.0;
			uint32_t Ticks = 0;
		};
		// Checks a Begin against what is held, and opens what is new in it.
		//
		// @return False when the tick is not for this host as it is. Then nothing
		//         may be simulated.
		bool AcceptShards(const TickExchangeCommand &command, std::vector<ShardAnswer> &answers);
		// Takes in what a Settle brings, and says how far each shard has got.
		bool TakeTransfers(std::span<const ShardTransfer> transfers, std::vector<ShardAnswer> &answers);
		// Carries out what is asked for cells on their way.
		bool MoveCells(std::span<const CellMoveCommand> commands, std::vector<CellMoveAnswer> &answers);
		// Asks the shards what is to leave them.
		void CollectOffers(uint64_t frame, std::vector<ShardOffer> &offers);
		// Counts what the shards cost in this tick, and asks each of them for its cells.
		void MeasureShards(bool report, std::vector<ShardLoad> &loads);

		Universe &Worlds;
		ShardOpener Opener;
		ShardTransferCallbacks Transfers;
		CellMoveShelf Moving;
		std::vector<CellTable> Tables;
		std::vector<HeldShard> Shards;
		Phase Stage = Phase::Idle;
		uint64_t LastFrame = 0;
		uint64_t ActiveFrame = 0;
		uint64_t FrameStartedNanoseconds = 0;
		uint32_t NextRound = 0;
		std::vector<std::byte> LastCommand;
		TickExchangeResult LastResult;
		FixedStepBarrierCallbacks Barrier;
		std::vector<FixedStepBarrierRecord> BarrierResults;
	};
}
