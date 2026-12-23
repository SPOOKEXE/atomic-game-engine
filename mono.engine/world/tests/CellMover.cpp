// The driver's half of a cell move without a driver: which step follows which, what
// ends it, and what its messages refuse to read.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/CellMover.hpp>
#include <engine/world/ShardTransfer.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.world.cellmover")
TEST_DEPENDS("engine.world.celltable")

using namespace engine;
using namespace engine::world;

namespace {
	constexpr CellUnit CELL{4, 0, 0};

	// Two shards that hold nothing but bytes.
	struct Pair {
		CellTable Table = *CellTable::Create(core::Name("Town"), *ParseCellSplit("x:0"));
		std::array<CellMoveShelf, 2> Shelves;
		ecs::Store World{"Town"};
		CellMover Mover;
		std::vector<uint64_t> Runs{1, 2};
		std::vector<std::byte> Contents;
		CellMoveState Seals = CellMoveState::Done;
		bool Reads = true;
		int Released = 0;
		// Changes an answer on its way.
		std::function<void(CellMoveAnswer &)> Spoil;
		ShardTransferCallbacks Callbacks;

		explicit Pair(size_t size) : Contents(size, std::byte{7}) {
			for (size_t at = 0; at < size; at += 97)
				Contents[at] = static_cast<std::byte>(at / 97);
			Callbacks.Offer = [](ecs::Store &, size_t, std::vector<ShardOffer> &) {};
			Callbacks.Release = [](ecs::Store &) {};
			Callbacks.Take = [](ecs::Store &, const ShardTransfer &) { return true; };
			Callbacks.Applied = [](const ecs::Store &) { return uint64_t{0}; };
			Callbacks.Check = [](const ShardOffer &) { return true; };
			Callbacks.SealCell =
				[this](
					ecs::Store &, const CellMoveCommand &, std::vector<std::byte> &bytes, std::string &reason
				) {
					if (Seals != CellMoveState::Done) reason = "somebody is in it";
					if (Seals == CellMoveState::Done) bytes = Contents;
					return Seals;
				};
			Callbacks.ReleaseCell = [this](ecs::Store &) { Released++; };
			Callbacks.CheckCell = [this](std::span<const std::byte>) { return Reads; };
			Callbacks.ListCell = [](std::span<const std::byte>) {
				return std::optional<std::vector<uint64_t>>(std::vector<uint64_t>{});
			};
		}

		// One tick, through the codecs.
		void Tick() {
			Mover.Tick(Table, Runs, true);
			for (uint32_t shard = 0; shard < 2; shard++) {
				if (Runs[shard] == 0) continue;
				std::vector<CellMoveCommand> commands, heard;
				Mover.Commands(Table, shard, commands);
				core::ByteWriter writer;
				REQUIRE(WriteCellMoves(writer, commands));
				core::ByteReader reader(writer.Bytes());
				REQUIRE(ReadCellMoves(reader, heard));
				REQUIRE(heard == commands);
				for (const CellMoveCommand &command : heard) {
					CellMoveAnswer answer = Shelves[shard].Answer(World, Callbacks, command);
					if (Spoil) Spoil(answer);
					Mover.Hear(shard, std::move(answer));
				}
			}
		}
	};
}

TEST_CASE("a cell is copied piece by piece and decided once", "[world][shards]") {
	Pair pair(3 * cell_move_limits::PIECE_BYTES + 11);
	std::string reason;
	REQUIRE(pair.Mover.Ask(pair.Table, CELL, 0, reason).has_value());
	CHECK_FALSE(pair.Mover.Ask(pair.Table, CELL, 0, reason).has_value());
	int ticks = 0;
	std::optional<CellMover::Ready> ready;
	for (; ticks < 20 && !ready; ticks++) {
		pair.Tick();
		ready = pair.Mover.TakeReady();
	}
	REQUIRE(ready.has_value());
	CHECK(ticks <= 9);
	CHECK(ready->Bytes == pair.Contents);
	CHECK(ready->From == 1);
	// Nothing more is asked while it is decided.
	std::vector<CellMoveCommand> none;
	pair.Mover.Commands(pair.Table, 0, none);
	CHECK(none.empty());
	pair.Mover.Decided(*ready, true, {});
	CHECK(pair.Mover.Idle());
	CHECK(pair.Mover.Outcomes().back().Moved);
	CHECK(pair.Released == 0);
	// The destination has it under the number the log names.
	CHECK_FALSE(pair.Shelves[0].Take("Town", ready->Asked.Number + 1).has_value());
	CHECK(pair.Shelves[0].Take("Town", ready->Asked.Number) == pair.Contents);
}

TEST_CASE("a cell that cannot go is given back and its order says why", "[world][shards]") {
	std::string reason;
	SECTION("somebody stays in it") {
		Pair pair(100);
		pair.Seals = CellMoveState::Waiting;
		REQUIRE(pair.Mover.Ask(pair.Table, CELL, 0, reason).has_value());
		for (uint64_t tick = 0; tick < cell_move_limits::DEADLINE_TICKS + 8; tick++)
			pair.Tick();
		CHECK(pair.Mover.Idle());
		CHECK(pair.Released == 1);
		CHECK_FALSE(pair.Mover.Outcomes().back().Moved);
		CHECK(pair.Mover.Outcomes().back().Reason == "somebody is in it");
	}
	SECTION("the other shard cannot read it") {
		Pair pair(100);
		pair.Reads = false;
		REQUIRE(pair.Mover.Ask(pair.Table, CELL, 0, reason).has_value());
		for (int tick = 0; tick < 12; tick++)
			pair.Tick();
		CHECK(pair.Mover.Idle());
		CHECK(pair.Released == 1);
		CHECK_FALSE(pair.Mover.Outcomes().back().Moved);
	}
	SECTION("it is said to be sealed and to be nothing") {
		Pair pair(100);
		pair.Spoil = [](CellMoveAnswer &answer) {
			if (answer.Operation == CellMoveOperation::Seal) answer.Bytes = 0;
		};
		REQUIRE(pair.Mover.Ask(pair.Table, CELL, 0, reason).has_value());
		for (int tick = 0; tick < 12; tick++)
			pair.Tick();
		CHECK(pair.Mover.Idle());
		CHECK(pair.Released == 1);
	}
	SECTION("bytes are damaged on every way") {
		Pair pair(2 * cell_move_limits::PIECE_BYTES);
		pair.Spoil = [](CellMoveAnswer &answer) {
			if (!answer.Piece.empty()) answer.Piece.back() ^= std::byte{1};
		};
		REQUIRE(pair.Mover.Ask(pair.Table, CELL, 0, reason).has_value());
		for (int tick = 0; tick < 40; tick++)
			pair.Tick();
		CHECK(pair.Mover.Idle());
		CHECK(pair.Released == cell_move_limits::TRIES);
		CHECK(pair.Mover.Outcomes().back().Reason.find("whole") != std::string::npos);
	}
	SECTION("a shard is lost once") {
		for (const size_t lost : {0u, 1u}) {
			Pair pair(4 * cell_move_limits::PIECE_BYTES);
			REQUIRE(pair.Mover.Ask(pair.Table, CELL, 0, reason).has_value());
			for (int tick = 0; tick < 4; tick++)
				pair.Tick();
			pair.Runs[lost] = 0;
			pair.Shelves[lost] = {};
			pair.Tick();
			CHECK_FALSE(pair.Mover.TakeReady().has_value());
			pair.Runs[lost] = 9;
			std::optional<CellMover::Ready> ready;
			for (int tick = 0; tick < 20 && !ready; tick++) {
				pair.Tick();
				ready = pair.Mover.TakeReady();
			}
			REQUIRE(ready.has_value());
			CHECK(ready->Bytes == pair.Contents);
		}
	}
}

TEST_CASE("cell move messages refuse what is cut short or too large", "[world][shards]") {
	CellMoveCommand stage{"Town", 3, CellMoveOperation::Stage, CELL, 5'000, 100, std::vector<std::byte>(900)};
	CellMoveAnswer read{
		"Town", 3, CellMoveOperation::Read, CellMoveState::Done, "", 5'000, 7, 100, stage.Piece
	};
	const auto refuses = [](const auto &message) {
		core::ByteWriter writer;
		(void)WriteCellMoves(writer, std::span(&message, 1));
		std::vector<std::decay_t<decltype(message)>> out;
		core::ByteReader reader(writer.Bytes());
		return !ReadCellMoves(reader, out);
	};
	CHECK_FALSE(refuses(stage));
	CHECK_FALSE(refuses(read));
	core::ByteWriter whole;
	REQUIRE(WriteCellMoves(whole, std::span(&stage, 1)));
	for (size_t size = 0; size < whole.Size(); size += 13) {
		core::ByteReader reader(whole.Bytes().first(size));
		std::vector<CellMoveCommand> out;
		CHECK_FALSE(ReadCellMoves(reader, out));
	}
	auto bad = stage;
	bad.Offset = 4'500;
	CHECK(refuses(bad));
	bad = stage;
	bad.Bytes = cell_move_limits::BYTES + 1;
	CHECK(refuses(bad));
	bad = stage;
	bad.Piece.resize(cell_move_limits::PIECE_BYTES + 1);
	bad.Bytes = cell_move_limits::BYTES;
	CHECK(refuses(bad));
	bad = stage;
	bad.Operation = CellMoveOperation::Seal;
	CHECK(refuses(bad));
	bad = stage;
	bad.Move = 0;
	CHECK(refuses(bad));
	auto wrong = read;
	wrong.Reason.assign(2'000, 'x');
	CHECK(refuses(wrong));
}
