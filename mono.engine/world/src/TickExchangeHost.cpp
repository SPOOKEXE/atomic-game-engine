#include <engine/core/Clock.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/ecs/SparseSet.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/world/TickExchangeHost.hpp>
#include <engine/world/Universe.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace engine::world {
	namespace {
		constexpr uint32_t CONTROL_MAGIC = 0x58454854;
		bool Valid(TickExchangeOperation operation, uint64_t frame) {
			return frame != 0 && operation <= TickExchangeOperation::Settle;
		}
		template <class Message>
		bool WriteBatch(core::ByteWriter &writer, const std::vector<Message> &messages) {
			if (messages.size() > MAXIMUM_TICK_EXCHANGE_MESSAGES) return false;
			writer.WriteUInt32(static_cast<uint32_t>(messages.size()));
			for (const auto &message : messages)
				if (!WriteTickExchange(writer, message) || writer.Size() > MAXIMUM_TICK_EXCHANGE_BYTES)
					return false;
			return writer.Size() <= MAXIMUM_TICK_EXCHANGE_BYTES;
		}
		template <class Message> bool ReadBatch(core::ByteReader &reader, std::vector<Message> &messages) {
			const auto count = reader.ReadUInt32();
			if (reader.Failed() || count > MAXIMUM_TICK_EXCHANGE_MESSAGES) return false;
			messages.resize(count);
			for (auto &message : messages)
				if (!ReadTickExchange(reader, message)) return false;
			return true;
		}
		bool WriteBarrierBatch(core::ByteWriter &writer, std::span<const FixedStepBarrierRecord> records) {
			if (records.size() > MAXIMUM_TICK_EXCHANGE_MESSAGES) return false;
			writer.WriteUInt32(static_cast<uint32_t>(records.size()));
			for (const auto &record : records) {
				if (record.World.empty() || record.Payload.size() > MAXIMUM_TICK_EXCHANGE_BYTES) return false;
				writer.WriteString(record.World);
				writer.WriteUInt32(static_cast<uint32_t>(record.Payload.size()));
				writer.WriteRaw(record.Payload.data(), record.Payload.size());
				if (writer.Size() > MAXIMUM_TICK_EXCHANGE_BYTES) return false;
			}
			return true;
		}
		bool ReadBarrierBatch(core::ByteReader &reader, std::vector<FixedStepBarrierRecord> &records) {
			const uint32_t count = reader.ReadUInt32();
			if (reader.Failed() || count > MAXIMUM_TICK_EXCHANGE_MESSAGES) return false;
			records.resize(count);
			for (auto &record : records) {
				record.World = reader.ReadString();
				const uint32_t bytes = reader.ReadUInt32();
				if (record.World.empty() || bytes > MAXIMUM_TICK_EXCHANGE_BYTES || bytes > reader.Remaining())
					return false;
				record.Payload.resize(bytes);
				reader.ReadRaw(record.Payload.data(), bytes);
				if (reader.Failed()) return false;
			}
			return true;
		}
		bool WriteShards(core::ByteWriter &writer, const TickExchangeCommand &command) {
			writer.WriteUInt32(static_cast<uint32_t>(command.Shards.size()));
			for (const ShardStamp &stamp : command.Shards) {
				writer.WriteString(stamp.World);
				writer.WriteUInt64(stamp.Run);
				writer.WriteUInt64(stamp.Revision);
				writer.WriteUInt32(stamp.Block);
			}
			writer.WriteUInt32(static_cast<uint32_t>(command.Tables.size()));
			for (const std::vector<std::byte> &table : command.Tables) {
				if (table.size() > MAXIMUM_TICK_EXCHANGE_BYTES) return false;
				writer.WriteUInt32(static_cast<uint32_t>(table.size()));
				writer.WriteRaw(table.data(), table.size());
			}
			return writer.Size() <= MAXIMUM_TICK_EXCHANGE_BYTES;
		}
		bool ReadShards(core::ByteReader &reader, TickExchangeCommand &command) {
			const uint32_t shards = reader.ReadUInt32();
			if (reader.Failed() || shards > MAXIMUM_TICK_EXCHANGE_MESSAGES) return false;
			for (uint32_t at = 0; at < shards && !reader.Failed(); at++) {
				ShardStamp &stamp = command.Shards.emplace_back();
				stamp.World = reader.ReadString();
				stamp.Run = reader.ReadUInt64();
				stamp.Revision = reader.ReadUInt64();
				stamp.Block = reader.ReadUInt32();
			}
			const uint32_t tables = reader.ReadUInt32();
			if (reader.Failed() || tables > MAXIMUM_TICK_EXCHANGE_MESSAGES) return false;
			for (uint32_t at = 0; at < tables; at++) {
				const uint32_t bytes = reader.ReadUInt32();
				if (reader.Failed() || bytes > reader.Remaining()) return false;
				std::vector<std::byte> &table = command.Tables.emplace_back(bytes);
				reader.ReadRaw(table.data(), bytes);
			}
			return !reader.Failed();
		}
		bool Valid(const ShardStamp &stamp) {
			return !stamp.World.empty() && stamp.Run != 0 && stamp.Revision != 0 && stamp.Block != 0 &&
				   stamp.Block < ecs::SparseSet::BLOCKS;
		}
		bool Valid(const ShardAnswer &answer) {
			return !answer.World.empty() && answer.Run != 0;
		}
		void Prefix(
			core::ByteWriter &writer,
			uint8_t direction,
			TickExchangeOperation operation,
			uint64_t frame,
			uint32_t round
		) {
			writer.WriteUInt32(CONTROL_MAGIC);
			writer.WriteUInt8(direction);
			writer.WriteUInt8(static_cast<uint8_t>(operation));
			writer.WriteUInt64(frame);
			writer.WriteUInt32(round);
		}
		bool Prefix(
			core::ByteReader &reader,
			uint8_t direction,
			TickExchangeOperation &operation,
			uint64_t &frame,
			uint32_t &round
		) {
			if (reader.Remaining() > MAXIMUM_TICK_EXCHANGE_BYTES || reader.ReadUInt32() != CONTROL_MAGIC ||
				reader.ReadUInt8() != direction)
				return false;
			operation = static_cast<TickExchangeOperation>(reader.ReadUInt8());
			frame = reader.ReadUInt64();
			round = reader.ReadUInt32();
			return !reader.Failed() && Valid(operation, frame);
		}
		bool NamesShards(TickExchangeOperation operation) {
			return operation == TickExchangeOperation::Begin || operation == TickExchangeOperation::Settle;
		}
		bool Valid(const TickExchangeCommand &command) {
			return Valid(command.Operation, command.Frame) && command.Round <= MAXIMUM_HOST_EXCHANGE_ROUNDS &&
				   std::isfinite(command.FrameSeconds) && command.FrameSeconds >= 0 &&
				   (command.Operation == TickExchangeOperation::Begin ? command.Round == 0
																	  : command.FrameSeconds == 0) &&
				   (NamesShards(command.Operation) || (command.Shards.empty() && command.Tables.empty())) &&
				   (command.Operation == TickExchangeOperation::Settle ||
					(command.Transfers.empty() && command.Moves.empty())) &&
				   command.Shards.size() <= MAXIMUM_TICK_EXCHANGE_MESSAGES &&
				   command.Tables.size() <= command.Shards.size() &&
				   std::all_of(
					   command.Shards.begin(),
					   command.Shards.end(),
					   [](const ShardStamp &stamp) { return Valid(stamp); }
				   ) &&
				   (command.Operation == TickExchangeOperation::End || !command.Measure) &&
				   (command.Operation == TickExchangeOperation::Serve || command.Requests.empty()) &&
				   (command.Operation == TickExchangeOperation::Apply || command.Replies.empty()) &&
				   (command.Operation == TickExchangeOperation::BarrierResolve ||
					command.BarrierRecords.empty());
		}
		bool Valid(const TickExchangeResult &result) {
			return Valid(result.Operation, result.Frame) && result.Round <= MAXIMUM_HOST_EXCHANGE_ROUNDS &&
				   result.Rounds <= MAXIMUM_HOST_EXCHANGE_ROUNDS &&
				   (result.Operation == TickExchangeOperation::Begin || result.Rounds == 0) &&
				   (NamesShards(result.Operation) || result.Shards.empty()) &&
				   (result.Operation == TickExchangeOperation::End ||
					(result.Offers.empty() && result.Loads.empty())) &&
				   (result.Operation == TickExchangeOperation::Settle || result.Moves.empty()) &&
				   (result.Success || (result.Requests.empty() && result.Replies.empty() &&
									   result.Rounds == 0 && result.Shards.empty() && result.Offers.empty() &&
									   result.Moves.empty() && result.Loads.empty())) &&
				   result.Shards.size() <= MAXIMUM_TICK_EXCHANGE_MESSAGES &&
				   std::all_of(
					   result.Shards.begin(),
					   result.Shards.end(),
					   [](const ShardAnswer &answer) { return Valid(answer); }
				   ) &&
				   (result.Operation == TickExchangeOperation::Collect || result.Requests.empty()) &&
				   (result.Operation == TickExchangeOperation::Serve || result.Replies.empty()) &&
				   (result.Operation == TickExchangeOperation::BarrierCollect ||
					result.BarrierRecords.empty());
		}
	}
	bool WriteTickExchangeControl(core::ByteWriter &writer, const TickExchangeCommand &command) {
		if (!Valid(command)) return false;
		core::ByteWriter encoded;
		Prefix(encoded, 0, command.Operation, command.Frame, command.Round);
		encoded.WriteFloat(command.FrameSeconds);
		encoded.WriteUInt8(command.Measure ? 1 : 0);
		if (!WriteShards(encoded, command) || !WriteBatch(encoded, command.Requests) ||
			!WriteBatch(encoded, command.Replies) || !WriteBarrierBatch(encoded, command.BarrierRecords) ||
			!WriteShardTransfers(encoded, command.Transfers) || !WriteCellMoves(encoded, command.Moves))
			return false;
		writer.WriteRaw(encoded.Bytes().data(), encoded.Size());
		return true;
	}
	bool ReadTickExchangeControl(core::ByteReader &reader, TickExchangeCommand &command) {
		TickExchangeCommand read;
		if (!Prefix(reader, 0, read.Operation, read.Frame, read.Round)) return false;
		read.FrameSeconds = reader.ReadFloat();
		const uint8_t measure = reader.ReadUInt8();
		read.Measure = measure == 1;
		if (measure > 1 || !ReadShards(reader, read) || !ReadBatch(reader, read.Requests) ||
			!ReadBatch(reader, read.Replies) || !ReadBarrierBatch(reader, read.BarrierRecords) ||
			!ReadShardTransfers(reader, read.Transfers) || !ReadCellMoves(reader, read.Moves) ||
			!reader.AtEnd() || !Valid(read))
			return false;
		command = std::move(read);
		return true;
	}
	bool WriteTickExchangeControl(core::ByteWriter &writer, const TickExchangeResult &result) {
		if (!Valid(result)) return false;
		core::ByteWriter encoded;
		Prefix(encoded, 1, result.Operation, result.Frame, result.Round);
		encoded.WriteUInt8(result.Success ? 1 : 0);
		encoded.WriteUInt32(result.Rounds);
		encoded.WriteUInt32(static_cast<uint32_t>(result.Shards.size()));
		for (const ShardAnswer &answer : result.Shards) {
			encoded.WriteString(answer.World);
			encoded.WriteUInt64(answer.Run);
			encoded.WriteUInt64(answer.Authored);
			encoded.WriteUInt64(answer.Applied);
		}
		if (!WriteBatch(encoded, result.Requests) || !WriteBatch(encoded, result.Replies) ||
			!WriteBarrierBatch(encoded, result.BarrierRecords) || !WriteShardOffers(encoded, result.Offers) ||
			!WriteCellMoves(encoded, result.Moves) || !WriteShardLoads(encoded, result.Loads))
			return false;
		writer.WriteRaw(encoded.Bytes().data(), encoded.Size());
		return true;
	}
	bool ReadTickExchangeControl(core::ByteReader &reader, TickExchangeResult &result) {
		TickExchangeResult read;
		if (!Prefix(reader, 1, read.Operation, read.Frame, read.Round)) return false;
		const auto success = reader.ReadUInt8();
		read.Success = success == 1;
		read.Rounds = reader.ReadUInt32();
		const uint32_t shards = reader.ReadUInt32();
		if (reader.Failed() || shards > MAXIMUM_TICK_EXCHANGE_MESSAGES) return false;
		for (uint32_t at = 0; at < shards && !reader.Failed(); at++) {
			ShardAnswer &answer = read.Shards.emplace_back();
			answer.World = reader.ReadString();
			answer.Run = reader.ReadUInt64();
			answer.Authored = reader.ReadUInt64();
			answer.Applied = reader.ReadUInt64();
		}
		if (success > 1 || !ReadBatch(reader, read.Requests) || !ReadBatch(reader, read.Replies) ||
			!ReadBarrierBatch(reader, read.BarrierRecords) || !ReadShardOffers(reader, read.Offers) ||
			!ReadCellMoves(reader, read.Moves) || !ReadShardLoads(reader, read.Loads) || !reader.AtEnd() ||
			!Valid(read))
			return false;
		result = std::move(read);
		return true;
	}
	TickExchangeHost::TickExchangeHost(Universe &universe) : Worlds(universe) {}
	TickExchangeHost::~TickExchangeHost() {
		Disconnect();
	}
	void TickExchangeHost::Disconnect() {
		if (Stage != Phase::Idle) Worlds.CancelTickExchangeFrame();
		Stage = Phase::Idle;
		ActiveFrame = 0;
		FrameStartedNanoseconds = 0;
		LastCommand.clear();
		LastResult = {};
		BarrierResults.clear();
	}
	void TickExchangeHost::SetFixedStepBarrier(FixedStepBarrierCallbacks callbacks) {
		if (Stage != Phase::Idle) Disconnect();
		Barrier = std::move(callbacks);
	}
	void TickExchangeHost::SetShardOpener(ShardOpener opener) {
		Opener = std::move(opener);
	}
	void TickExchangeHost::SetShardTransfers(ShardTransferCallbacks callbacks) {
		Transfers = std::move(callbacks);
	}
	bool
	TickExchangeHost::AcceptShards(const TickExchangeCommand &command, std::vector<ShardAnswer> &answers) {
		// A world that was taken away and given back is another one under its name.
		std::erase_if(Shards, [&](const HeldShard &held) {
			if (Worlds.Find(held.World) == held.Id) return false;
			Moving.Forget(held.World.Text());
			return true;
		});
		if (command.Shards.empty() && Shards.empty()) return true;

		for (const std::vector<std::byte> &bytes : command.Tables) {
			core::ByteReader reader(bytes);
			std::optional<CellTable> table = CellTable::Read(reader);
			if (!table || !reader.AtEnd()) return false;
			const auto held = std::find_if(Tables.begin(), Tables.end(), [&](const CellTable &known) {
				return known.World() == table->World();
			});
			if (held == Tables.end())
				Tables.push_back(std::move(*table));
			else if (table->Revision() < held->Revision())
				return false;
			else
				*held = std::move(*table);
		}

		// All of it is checked before a world is touched.
		struct Wanted {
			HeldShard Shard;
			const CellTable *Table = nullptr;
			uint32_t Number = 0;
			uint32_t Block = 0;
		};
		std::vector<Wanted> wanted;
		for (const ShardStamp &stamp : command.Shards) {
			Wanted &next = wanted.emplace_back();
			next.Shard.World = core::Name(stamp.World);
			next.Shard.Id = Worlds.Find(next.Shard.World);
			if (!next.Shard.Id.IsValid() || Worlds.IsRemote(next.Shard.Id)) return false;
			for (const CellTable &table : Tables) {
				if (const auto number = table.ShardOf(next.Shard.World)) {
					next.Table = &table;
					next.Number = *number;
				}
			}
			if (next.Table == nullptr || next.Table->Revision() != stamp.Revision) return false;
			const auto held = std::find_if(Shards.begin(), Shards.end(), [&](const HeldShard &known) {
				return known.World == next.Shard.World;
			});
			if (held != Shards.end()) {
				if (held->Run != stamp.Run) {
					ENGINE_ERROR(
						"world '{}' runs here under grant {}, and the driver asks for grant {}.",
						stamp.World,
						held->Run,
						stamp.Run
					);
					return false;
				}
				next.Shard = *held;
			}
			next.Shard.Run = stamp.Run;
			next.Block = stamp.Block;
		}
		// A shard the driver no longer counts on would simulate beside its successor.
		for (const HeldShard &held : Shards) {
			if (std::none_of(wanted.begin(), wanted.end(), [&](const Wanted &next) {
					return next.Shard.World == held.World;
				}))
				return false;
		}

		for (Wanted &next : wanted) {
			if (next.Shard.Revision != next.Table->Revision()) {
				const auto authored = Opener ? Opener(next.Shard.Id, *next.Table, next.Number, next.Block)
											 : std::optional<uint64_t>{};
				if (!authored) return false;
				next.Shard.Authored = *authored;
				next.Shard.Revision = next.Table->Revision();
				std::erase_if(Shards, [&](const HeldShard &held) { return held.World == next.Shard.World; });
				Shards.push_back(next.Shard);
			}
			ShardAnswer &answer = answers.emplace_back();
			answer = {std::string(next.Shard.World.Text()), next.Shard.Run, next.Shard.Authored};
			if (Transfers.Valid())
				(void)Worlds.Enter(next.Shard.Id, [&](ecs::Store &store) {
					answer.Applied = Transfers.Applied(store);
				});
		}
		return true;
	}
	bool TickExchangeHost::TakeTransfers(
		std::span<const ShardTransfer> transfers, std::vector<ShardAnswer> &answers
	) {
		for (const ShardTransfer &transfer : transfers) {
			const auto held = std::find_if(Shards.begin(), Shards.end(), [&](const HeldShard &shard) {
				return shard.World.Text() == transfer.World;
			});
			const auto answer = std::find_if(answers.begin(), answers.end(), [&](const ShardAnswer &known) {
				return known.World == transfer.World;
			});
			if (!Transfers.Valid() || held == Shards.end() || answer == answers.end()) return false;
			// Sent again because an answer was lost.
			if (transfer.Sequence != 0 && transfer.Sequence <= answer->Applied) continue;
			bool taken = false;
			(void)Worlds.Enter(held->Id, [&](ecs::Store &store) {
				if (transfer.Cell && transfer.Arriving) {
					ShardTransfer whole = transfer;
					auto staged = Moving.Take(transfer.World, transfer.Move);
					if (!staged) return;
					whole.Payload = std::move(*staged);
					taken = Transfers.Take(store, whole);
				} else {
					taken = Transfers.Take(store, transfer);
					// It is another shard's now, so nobody reads it here again.
					if (transfer.Cell) Moving.Forget(transfer.World);
				}
				answer->Applied = Transfers.Applied(store);
			});
			if (!taken) {
				ENGINE_ERROR(
					"shard '{}' could not take in entry {} of the transfer log.",
					transfer.World,
					transfer.Sequence
				);
				return false;
			}
		}
		return true;
	}
	bool TickExchangeHost::MoveCells(
		std::span<const CellMoveCommand> commands, std::vector<CellMoveAnswer> &answers
	) {
		for (const CellMoveCommand &command : commands) {
			const auto held = std::find_if(Shards.begin(), Shards.end(), [&](const HeldShard &shard) {
				return shard.World.Text() == command.World;
			});
			if (held == Shards.end()) return false;
			(void)Worlds.Enter(held->Id, [&](ecs::Store &store) {
				answers.push_back(Moving.Answer(store, Transfers, command));
			});
		}
		return answers.size() == commands.size();
	}
	void TickExchangeHost::CollectOffers(uint64_t frame, std::vector<ShardOffer> &offers) {
		if (!Transfers.Valid() || Shards.empty()) return;
		std::vector<const HeldShard *> order;
		for (const HeldShard &shard : Shards)
			order.push_back(&shard);
		std::sort(order.begin(), order.end(), [](const HeldShard *left, const HeldShard *right) {
			return left->World.Text() < right->World.Text();
		});
		// Another one first each tick, so a busy shard does not take all the room.
		std::rotate(
			order.begin(), order.begin() + static_cast<std::ptrdiff_t>(frame % order.size()), order.end()
		);
		size_t bytes = 0;
		for (const HeldShard *shard : order) {
			// What is left has to hold the largest set there may be.
			if (bytes + shard_transfer_limits::BYTES > shard_transfer_limits::OFFER_BYTES) return;
			const size_t before = offers.size();
			(void)Worlds.Enter(shard->Id, [&](ecs::Store &store) {
				Transfers.Offer(store, shard_transfer_limits::OFFER_BYTES - bytes, offers);
			});
			for (size_t at = before; at < offers.size(); at++) {
				offers[at].World = shard->World.Text();
				bytes += offers[at].Payload.size() + offers[at].Handles.size() * sizeof(uint64_t);
			}
		}
	}
	void TickExchangeHost::MeasureShards(bool report, std::vector<ShardLoad> &loads) {
		if (!Transfers.Load) return;
		for (HeldShard &shard : Shards) {
			shard.Milliseconds += static_cast<double>(Worlds.StatisticsOf(shard.Id).LastTickMilliseconds);
			shard.Ticks++;
			if (!report || loads.size() >= cell_table_limits::SHARDS) continue;
			ShardLoad &load = loads.emplace_back();
			load.World = shard.World.Text();
			load.Milliseconds = static_cast<float>(shard.Milliseconds / shard.Ticks);
			shard.Milliseconds = 0.0;
			shard.Ticks = 0;
			(void)Worlds.Enter(shard.Id, [&](ecs::Store &store) {
				Transfers.Load(store, load.Milliseconds, load);
			});
		}
	}
	TickExchangeResult
	TickExchangeHost::Handle(const TickExchangeCommand &command, std::optional<double> clockSeconds) {
		TickExchangeResult result;
		result.Operation = command.Operation;
		result.Frame = command.Frame;
		result.Round = command.Round;
		core::ByteWriter encoded;
		if (!WriteTickExchangeControl(encoded, command)) return result;
		if (std::equal(
				encoded.Bytes().begin(), encoded.Bytes().end(), LastCommand.begin(), LastCommand.end()
			))
			return LastResult;
		if (command.Operation == TickExchangeOperation::Settle) {
			if (Stage != Phase::Idle || command.Frame <= LastFrame || Worlds.TickExchangeFrameOpen())
				return result;
			std::vector<ShardAnswer> answers;
			result.Success = AcceptShards(command, answers) && TakeTransfers(command.Transfers, answers) &&
							 MoveCells(command.Moves, result.Moves);
			if (result.Success) result.Shards = std::move(answers);
		} else if (command.Operation == TickExchangeOperation::Begin) {
			if (Stage != Phase::Idle || command.Frame <= LastFrame || Worlds.TickExchangeFrameOpen())
				return result;
			LastFrame = command.Frame;
			std::vector<ShardAnswer> answers;
			if (!AcceptShards(command, answers)) return result;
			// The driver has said what became of every offer it means to take.
			if (Transfers.Valid())
				for (const HeldShard &shard : Shards)
					(void)Worlds.Enter(shard.Id, [&](ecs::Store &store) { Transfers.Release(store); });
			const int rounds = Worlds.BeginTickExchangeFrame(command.FrameSeconds, clockSeconds);
			if (rounds < 0) return result;
			if (static_cast<uint32_t>(rounds) > MAXIMUM_HOST_EXCHANGE_ROUNDS) {
				Worlds.CancelTickExchangeFrame();
				return result;
			}
			ActiveFrame = command.Frame;
			FrameStartedNanoseconds = core::Clock::Nanoseconds();
			NextRound = 0;
			Stage = Phase::Between;
			result.Rounds = static_cast<uint32_t>(rounds);
			result.Shards = std::move(answers);
			result.Success = true;
		} else {
			if (Stage == Phase::Idle || command.Frame != ActiveFrame ||
				(command.Operation != TickExchangeOperation::Cancel && command.Round != NextRound))
				return result;
			switch (command.Operation) {
			case TickExchangeOperation::Collect:
				if (Stage != Phase::Between || NextRound >= MAXIMUM_HOST_EXCHANGE_ROUNDS) return result;
				result.Success =
					Worlds.BeginTickExchangeRound() && Worlds.CollectTickExchangeRequests(result.Requests);
				if (result.Success) Stage = Phase::Collected;
				break;
			case TickExchangeOperation::Serve:
				if (Stage != Phase::Collected) return result;
				result.Success = Worlds.ServeTickExchangeRequests(command.Requests, result.Replies);
				if (result.Success) Stage = Phase::Served;
				break;
			case TickExchangeOperation::Apply:
				if (Stage != Phase::Served || NextRound == std::numeric_limits<uint32_t>::max())
					return result;
				result.Success = Worlds.ApplyTickExchangeReplies(command.Replies);
				if (result.Success) {
					if (!Barrier.Valid()) {
						result.Success = Worlds.FinishTickExchangeRound();
						if (result.Success) {
							++NextRound;
							Stage = Phase::Between;
						}
					} else {
						Stage = Phase::Applied;
					}
				}
				break;
			case TickExchangeOperation::BarrierCollect:
				if (!Barrier.Valid() || Stage != Phase::Applied) return result;
				BarrierResults.clear();
				result.Success = Worlds.AdvanceTickExchangeRoundToPhysics() &&
								 Worlds.CollectFixedStepBarrier(
									 [&](WorldId, ecs::Store &store, std::vector<std::byte> &out) {
										 Barrier.Collect(store, out);
									 },
									 BarrierResults
								 );
				if (result.Success) {
					result.BarrierRecords = BarrierResults;
					Stage = Phase::BarrierCollected;
				}
				break;
			case TickExchangeOperation::BarrierResolve:
				if (!Barrier.Valid() || Stage != Phase::BarrierCollected) return result;
				BarrierResults = command.BarrierRecords;
				result.Success = true;
				if (result.Success) Stage = Phase::BarrierResolved;
				break;
			case TickExchangeOperation::BarrierApply:
				if (!Barrier.Valid() || Stage != Phase::BarrierResolved ||
					NextRound == std::numeric_limits<uint32_t>::max())
					return result;
				result.Success = Worlds.ApplyFixedStepBarrier(
									 [&](WorldId, ecs::Store &store, std::span<const std::byte> bytes) {
										 return Barrier.Apply(store, bytes);
									 },
									 BarrierResults
								 ) &&
								 Worlds.FinishTickExchangeRound();
				if (result.Success) {
					BarrierResults.clear();
					++NextRound;
					Stage = Phase::Between;
				}
				break;
			case TickExchangeOperation::End:
				if (Stage != Phase::Between) return result;
				result.Success = Worlds.EndTickExchangeFrame();
				if (result.Success) {
					CollectOffers(command.Frame, result.Offers);
					MeasureShards(command.Measure, result.Loads);
					const uint64_t ended = core::Clock::Nanoseconds();
					const float milliseconds = static_cast<float>(
						static_cast<double>(ended - FrameStartedNanoseconds) / 1'000'000.0
					);
					core::FrameGraph::ReportedScope wholeTick(
						"Universe::Tick", core::ProfileCategory::Simulation, milliseconds
					);
					core::FrameGraph::ReportedScope worlds(
						"worlds (driver)", core::ProfileCategory::ECS, milliseconds
					);
					Stage = Phase::Idle;
					ActiveFrame = 0;
					FrameStartedNanoseconds = 0;
				}
				break;
			case TickExchangeOperation::Cancel:
				Worlds.CancelTickExchangeFrame();
				Stage = Phase::Idle;
				ActiveFrame = 0;
				result.Success = true;
				break;
			case TickExchangeOperation::Begin:
			case TickExchangeOperation::Settle:
				break;
			}
		}
		if (!result.Success) {
			result.Requests.clear();
			result.Replies.clear();
			result.BarrierRecords.clear();
			result.Shards.clear();
			result.Offers.clear();
			result.Loads.clear();
			result.Moves.clear();
		}
		LastCommand.assign(encoded.Bytes().begin(), encoded.Bytes().end());
		LastResult = result;
		return result;
	}
}
