#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/world/CellMover.hpp>
#include <engine/world/ShardTransfer.hpp>
#include <engine/world/TickExchange.hpp>

#include <algorithm>

namespace engine::world {

	namespace {
		namespace move_limits = cell_move_limits;

		void WriteUnit(core::ByteWriter &writer, const CellUnit &unit) {
			writer.WriteInt32(unit.X);
			writer.WriteInt32(unit.Y);
			writer.WriteInt32(unit.Z);
		}
		CellUnit ReadUnit(core::ByteReader &reader) {
			CellUnit unit;
			unit.X = reader.ReadInt32();
			unit.Y = reader.ReadInt32();
			unit.Z = reader.ReadInt32();
			return unit;
		}
		void WritePiece(core::ByteWriter &writer, std::span<const std::byte> piece) {
			writer.WriteUInt32(static_cast<uint32_t>(piece.size()));
			writer.WriteRaw(piece.data(), piece.size());
		}
		bool ReadPiece(core::ByteReader &reader, std::vector<std::byte> &piece) {
			const uint32_t bytes = reader.ReadUInt32();
			if (reader.Failed() || bytes > move_limits::PIECE_BYTES || bytes > reader.Remaining())
				return false;
			piece.resize(bytes);
			return reader.ReadRaw(piece.data(), bytes);
		}
		bool AreBounds(uint64_t bytes, uint64_t offset, size_t piece) {
			return bytes <= move_limits::BYTES && offset <= bytes && piece <= bytes - offset;
		}
		std::vector<std::byte> PieceOf(std::span<const std::byte> bytes, uint64_t offset) {
			const std::span<const std::byte> piece =
				bytes.subspan(offset, std::min<size_t>(bytes.size() - offset, move_limits::PIECE_BYTES));
			return {piece.begin(), piece.end()};
		}
	}

	const char *Describe(CellMoveOperation operation) {
		switch (operation) {
		case CellMoveOperation::Check:
			return "check";
		case CellMoveOperation::Seal:
			return "seal";
		case CellMoveOperation::Read:
			return "read";
		case CellMoveOperation::Stage:
			return "stage";
		case CellMoveOperation::Release:
			return "release";
		}
		return "?";
	}

	uint64_t HashCellBytes(uint64_t hash, std::span<const std::byte> bytes) {
		for (const std::byte byte : bytes)
			hash = (hash ^ std::to_integer<uint64_t>(byte)) * 1'099'511'628'211ull;
		return hash;
	}

	bool WriteCellMoves(core::ByteWriter &writer, std::span<const CellMoveCommand> commands) {
		if (commands.size() > MAXIMUM_TICK_EXCHANGE_MESSAGES) return false;
		writer.WriteUInt32(static_cast<uint32_t>(commands.size()));
		for (const CellMoveCommand &command : commands) {
			writer.WriteString(command.World);
			writer.WriteUInt64(command.Move);
			writer.WriteUInt8(static_cast<uint8_t>(command.Operation));
			WriteUnit(writer, command.Unit);
			writer.WriteUInt32(command.To);
			writer.WriteUInt8(command.Busy ? 1 : 0);
			writer.WriteUInt64(command.Bytes);
			writer.WriteUInt64(command.Offset);
			WritePiece(writer, command.Piece);
		}
		return writer.Size() <= MAXIMUM_TICK_EXCHANGE_BYTES;
	}

	bool ReadCellMoves(core::ByteReader &reader, std::vector<CellMoveCommand> &out) {
		const uint32_t count = reader.ReadUInt32();
		if (reader.Failed() || count > MAXIMUM_TICK_EXCHANGE_MESSAGES) return false;
		std::vector<CellMoveCommand> read(count);
		for (CellMoveCommand &command : read) {
			command.World = reader.ReadString();
			command.Move = reader.ReadUInt64();
			const uint8_t operation = reader.ReadUInt8();
			command.Operation = static_cast<CellMoveOperation>(operation);
			command.Unit = ReadUnit(reader);
			command.To = reader.ReadUInt32();
			const uint8_t busy = reader.ReadUInt8();
			command.Busy = busy == 1;
			command.Bytes = reader.ReadUInt64();
			command.Offset = reader.ReadUInt64();
			if (!ReadPiece(reader, command.Piece) || command.World.empty() || command.Move == 0 || busy > 1 ||
				command.To >= cell_table_limits::SHARDS ||
				operation > static_cast<uint8_t>(CellMoveOperation::Release) || !IsValid(command.Unit) ||
				!AreBounds(command.Bytes, command.Offset, command.Piece.size()) ||
				(command.Operation != CellMoveOperation::Stage && !command.Piece.empty()))
				return false;
		}
		out = std::move(read);
		return true;
	}

	bool WriteCellMoves(core::ByteWriter &writer, std::span<const CellMoveAnswer> answers) {
		if (answers.size() > MAXIMUM_TICK_EXCHANGE_MESSAGES) return false;
		writer.WriteUInt32(static_cast<uint32_t>(answers.size()));
		for (const CellMoveAnswer &answer : answers) {
			writer.WriteString(answer.World);
			writer.WriteUInt64(answer.Move);
			writer.WriteUInt8(static_cast<uint8_t>(answer.Operation));
			writer.WriteUInt8(static_cast<uint8_t>(answer.State));
			writer.WriteString(answer.Reason);
			writer.WriteUInt64(answer.Bytes);
			writer.WriteUInt64(answer.Hash);
			writer.WriteUInt64(answer.Offset);
			WritePiece(writer, answer.Piece);
		}
		return writer.Size() <= MAXIMUM_TICK_EXCHANGE_BYTES;
	}

	bool ReadCellMoves(core::ByteReader &reader, std::vector<CellMoveAnswer> &out) {
		const uint32_t count = reader.ReadUInt32();
		if (reader.Failed() || count > MAXIMUM_TICK_EXCHANGE_MESSAGES) return false;
		std::vector<CellMoveAnswer> read(count);
		for (CellMoveAnswer &answer : read) {
			answer.World = reader.ReadString();
			answer.Move = reader.ReadUInt64();
			const uint8_t operation = reader.ReadUInt8();
			answer.Operation = static_cast<CellMoveOperation>(operation);
			const uint8_t state = reader.ReadUInt8();
			answer.State = static_cast<CellMoveState>(state);
			answer.Reason = reader.ReadString();
			answer.Bytes = reader.ReadUInt64();
			answer.Hash = reader.ReadUInt64();
			answer.Offset = reader.ReadUInt64();
			if (!ReadPiece(reader, answer.Piece) || answer.World.empty() || answer.Move == 0 ||
				operation > static_cast<uint8_t>(CellMoveOperation::Release) ||
				state > static_cast<uint8_t>(CellMoveState::Refused) || answer.Reason.size() > 1024 ||
				!AreBounds(answer.Bytes, answer.Offset, answer.Piece.size()) ||
				(answer.Operation != CellMoveOperation::Read && !answer.Piece.empty()))
				return false;
		}
		out = std::move(read);
		return true;
	}

	CellMoveAnswer CellMoveShelf::Answer(
		ecs::Store &store, const ShardTransferCallbacks &callbacks, const CellMoveCommand &command
	) {
		CellMoveAnswer answer;
		answer.World = command.World;
		answer.Move = command.Move;
		answer.Operation = command.Operation;
		const auto refuse = [&](std::string reason) {
			answer.State = CellMoveState::Refused;
			answer.Reason = std::move(reason);
			return answer;
		};
		if (!callbacks.MovesCells()) return refuse("this host cannot move cells");
		switch (command.Operation) {
		case CellMoveOperation::Check:
			Staged.erase(command.World);
			break;
		case CellMoveOperation::Seal: {
			Held &held = Sealed[command.World];
			if (held.Move != command.Move) {
				held = {};
				held.Move = command.Move;
			}
			if (held.Size == 0) {
				answer.State = callbacks.SealCell(store, command, held.Bytes, answer.Reason);
				if (answer.State != CellMoveState::Done) return answer;
				held.Size = held.Bytes.size();
				if (held.Size == 0 || held.Size > move_limits::BYTES) {
					held = {};
					return refuse("the cell is larger than a move may carry");
				}
			}
			answer.Bytes = held.Size;
			break;
		}
		case CellMoveOperation::Read: {
			const auto known = Sealed.find(command.World);
			if (known == Sealed.end() || known->second.Move != command.Move || known->second.Size == 0 ||
				command.Offset >= known->second.Size)
				return refuse("the cell is not sealed");
			Held &held = known->second;
			answer.Bytes = held.Size;
			answer.Offset = command.Offset;
			answer.Piece = PieceOf(held.Bytes, command.Offset);
			// Read again after a lost answer, it is hashed from the start.
			if (command.Offset != held.Hashed) {
				held.Hash = HashCellBytes(CELL_HASH_SEED, std::span(held.Bytes).first(command.Offset));
				held.Hashed = command.Offset;
			}
			held.Hash = HashCellBytes(held.Hash, answer.Piece);
			held.Hashed += answer.Piece.size();
			answer.Hash = held.Hash;
			break;
		}
		case CellMoveOperation::Stage: {
			Held &held = Staged[command.World];
			if (held.Move != command.Move || held.Size != command.Bytes) {
				held = {};
				held.Move = command.Move;
				held.Size = command.Bytes;
			}
			if (command.Offset == held.Bytes.size() && !command.Piece.empty()) {
				held.Bytes.insert(held.Bytes.end(), command.Piece.begin(), command.Piece.end());
				held.Hash = HashCellBytes(held.Hash, command.Piece);
			}
			answer.Bytes = held.Bytes.size();
			answer.Hash = held.Hash;
			if (held.Bytes.size() == held.Size && !held.Checked) {
				held.Checked = callbacks.CheckCell(held.Bytes);
				if (!held.Checked) {
					Staged.erase(command.World);
					return refuse("the bytes of the cell cannot be read by the shard they are for");
				}
			}
			break;
		}
		case CellMoveOperation::Release:
			Sealed.erase(command.World);
			callbacks.ReleaseCell(store);
			break;
		}
		return answer;
	}

	std::optional<std::vector<std::byte>> CellMoveShelf::Take(std::string_view world, uint64_t move) {
		const auto known = Staged.find(world);
		if (known == Staged.end() || known->second.Move != move || !known->second.Checked)
			return std::nullopt;
		std::vector<std::byte> bytes = std::move(known->second.Bytes);
		Staged.erase(known);
		return bytes;
	}

	void CellMoveShelf::Forget(std::string_view world) {
		if (const auto known = Sealed.find(world); known != Sealed.end()) Sealed.erase(known);
		if (const auto known = Staged.find(world); known != Staged.end()) Staged.erase(known);
	}

	std::optional<uint64_t> CellMover::Ask(
		const CellTable &table, const CellUnit &unit, uint32_t to, std::string &reason, bool busy
	) {
		const auto refuse = [&](const char *why) -> std::optional<uint64_t> {
			reason = why;
			return std::nullopt;
		};
		if (!IsValid(unit)) return refuse("there is no such cell");
		if (to >= table.ShardCount()) return refuse("there is no such shard");
		if (table.OwnerOf(unit).Shard == to) return refuse("that shard has the cell already");
		if ((Step != Stage::Idle && Asked.Unit == unit) ||
			std::ranges::any_of(Waiting, [&](const Order &order) { return order.Unit == unit; }))
			return refuse("the cell is on its way already");
		if (Waiting.size() >= move_limits::WAITING) return refuse("too many cells wait to move");
		Waiting.push_back({Next++, unit, to, busy});
		return Waiting.back().Number;
	}

	void CellMover::Start(const CellTable &table, std::span<const uint64_t> runs) {
		const CellOwner owner = table.OwnerOf(Asked.Unit);
		if (owner.Shard == Asked.To) {
			Finish(false, "that shard has the cell already");
			return;
		}
		// A shard that is being brought back is waited for.
		if (owner.Shard >= runs.size() || Asked.To >= runs.size() || runs[owner.Shard] == 0 ||
			runs[Asked.To] == 0)
			return;
		From = owner.Shard;
		Epoch = owner.Epoch;
		FromRun = runs[From];
		ToRun = runs[Asked.To];
		// Never one an earlier try had, so a late answer to that says nothing here.
		Try = Next++;
		Ticks = 0;
		ClosedAt = 0;
		Bytes.clear();
		Size = 0;
		Hash = CELL_HASH_SEED;
		Staged = 0;
		StagedHash = CELL_HASH_SEED;
		Step = Stage::Checking;
	}

	void CellMover::Tick(const CellTable &table, std::span<const uint64_t> runs, bool clear) {
		AskedFrom = AskedTo = false;
		if (Step == Stage::Idle) {
			if (Tries == 0) {
				if (Waiting.empty() || !clear) return;
				Asked = Waiting.front();
				Waiting.pop_front();
				Tries = 1;
			}
			Start(table, runs);
			return;
		}
		Ticks++;
		const auto runOf = [&](uint32_t shard) { return shard < runs.size() ? runs[shard] : 0; };
		if (Step == Stage::Releasing) {
			// The one that comes back puts the cell in its world by itself.
			if (runOf(From) != FromRun) {
				Step = Stage::Idle;
				if (!Again) Finish(false, Failure);
			}
			return;
		}
		if (runOf(From) != FromRun)
			Abort("the shard that had it was lost", true);
		else if (runOf(Asked.To) != ToRun)
			Abort("the shard it was for was lost", true);
		else if (Ticks > move_limits::DEADLINE_TICKS)
			Abort(Failure.empty() ? "it took too long" : Failure, false);
	}

	void CellMover::Commands(const CellTable &table, uint32_t shard, std::vector<CellMoveCommand> &out) {
		const auto add = [&](CellMoveOperation operation) -> CellMoveCommand & {
			CellMoveCommand &command = out.emplace_back();
			command.World = table.NameOf(shard).Text();
			command.Move = Try;
			command.Operation = operation;
			command.Unit = Asked.Unit;
			command.To = Asked.To;
			command.Busy = Asked.Busy;
			return command;
		};
		if (Step == Stage::Idle || Step == Stage::Ready) return;
		if (shard == From && !std::exchange(AskedFrom, true)) {
			if (Step == Stage::Sealing) (void)add(CellMoveOperation::Seal);
			if (Step == Stage::Releasing) (void)add(CellMoveOperation::Release);
			if (Step == Stage::Copying && Bytes.size() < Size) {
				CellMoveCommand &command = add(CellMoveOperation::Read);
				command.Bytes = Size;
				command.Offset = Bytes.size();
			}
		}
		if (shard == Asked.To && !std::exchange(AskedTo, true)) {
			if (Step == Stage::Checking) (void)add(CellMoveOperation::Check);
			if (Step == Stage::Copying && Staged < Bytes.size()) {
				CellMoveCommand &command = add(CellMoveOperation::Stage);
				command.Bytes = Size;
				command.Offset = Staged;
				command.Piece = PieceOf(Bytes, Staged);
			}
		}
	}

	void CellMover::Hear(uint32_t shard, CellMoveAnswer &&answer) {
		if (Step == Stage::Idle || answer.Move != Try) return;
		if (Step == Stage::Releasing) {
			if (shard != From || answer.Operation != CellMoveOperation::Release) return;
			Step = Stage::Idle;
			if (!Again) Finish(false, Failure);
			return;
		}
		if (answer.State == CellMoveState::Refused) {
			Abort(answer.Reason.empty() ? "it was refused" : answer.Reason, false);
			return;
		}
		if (answer.State == CellMoveState::Waiting) {
			// Said if it lasts too long.
			Failure = answer.Reason;
			return;
		}
		if (shard == Asked.To && Step == Stage::Checking && answer.Operation == CellMoveOperation::Check) {
			Step = Stage::Sealing;
		} else if (shard == From && Step == Stage::Sealing && answer.Operation == CellMoveOperation::Seal) {
			if (answer.Bytes == 0) {
				Abort("it was sealed as nothing", false);
				return;
			}
			Size = answer.Bytes;
			ClosedAt = Ticks;
			Failure.clear();
			Step = Stage::Copying;
		} else if (shard == From && Step == Stage::Copying && answer.Operation == CellMoveOperation::Read) {
			if (answer.Offset != Bytes.size() || answer.Bytes != Size || answer.Piece.empty()) return;
			Hash = HashCellBytes(Hash, answer.Piece);
			Bytes.insert(Bytes.end(), answer.Piece.begin(), answer.Piece.end());
			if (Hash != answer.Hash) Abort("its bytes did not arrive whole", true);
		} else if (shard == Asked.To && Step == Stage::Copying &&
				   answer.Operation == CellMoveOperation::Stage) {
			if (answer.Bytes > Bytes.size()) {
				Abort("its bytes did not arrive whole", true);
				return;
			}
			if (answer.Bytes > Staged)
				StagedHash =
					HashCellBytes(StagedHash, std::span(Bytes).subspan(Staged, answer.Bytes - Staged));
			Staged = answer.Bytes;
			if (StagedHash != answer.Hash)
				Abort("its bytes did not arrive whole", true);
			else if (Staged == Size)
				Step = Stage::Ready;
		}
	}

	std::optional<CellMover::Ready> CellMover::TakeReady() {
		if (Step != Stage::Ready) return std::nullopt;
		Order named = Asked;
		// The log and both shards know it by the number of the try.
		named.Number = Try;
		return Ready{named, From, Epoch, std::move(Bytes), Hash};
	}

	void CellMover::Decided(const Ready &, bool moved, std::string reason) {
		if (!moved) {
			Abort(std::move(reason), false);
			return;
		}
		core::Metrics::Count("shard.cells.moved", 1.0);
		Step = Stage::Idle;
		Finish(true, {});
	}

	void CellMover::Abort(std::string reason, bool again) {
		core::Metrics::Count("shard.cells.aborted", 1.0);
		Again = again && Tries < move_limits::TRIES;
		if (Again) Tries++;
		Failure = std::move(reason);
		ENGINE_WARN(
			"cell {},{},{} stays with its shard: {}{}",
			Asked.Unit.X,
			Asked.Unit.Y,
			Asked.Unit.Z,
			Failure,
			Again ? ". It is tried again" : ""
		);
		Bytes.clear();
		Step = Stage::Releasing;
	}

	void CellMover::Finish(bool moved, std::string reason) {
		Finished.push_back(
			{Asked, From, moved, std::move(reason), Size, moved && Ticks > ClosedAt ? Ticks - ClosedAt : 0}
		);
		if (Finished.size() > move_limits::REMEMBERED) Finished.pop_front();
		Tries = 0;
		Again = false;
		Failure.clear();
		Bytes.clear();
	}

	std::optional<std::pair<CellMover::Order, CellMoveOperation>> CellMover::Current() const {
		switch (Step) {
		case Stage::Idle:
			return std::nullopt;
		case Stage::Checking:
			return std::pair(Asked, CellMoveOperation::Check);
		case Stage::Sealing:
			return std::pair(Asked, CellMoveOperation::Seal);
		case Stage::Copying:
			return std::pair(Asked, Bytes.size() < Size ? CellMoveOperation::Read : CellMoveOperation::Stage);
		case Stage::Ready:
			return std::pair(Asked, CellMoveOperation::Stage);
		case Stage::Releasing:
			return std::pair(Asked, CellMoveOperation::Release);
		}
		return std::nullopt;
	}
}
