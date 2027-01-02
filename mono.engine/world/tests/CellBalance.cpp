// Which cell a busy shard gives away: only when it stays busy, only next door, and
// never to and fro.

#include <engine/core/Bytes.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/CellBalance.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.world.cellbalance")
TEST_TIER("fast")

using namespace engine::world;
using engine::core::ByteReader;
using engine::core::ByteWriter;
using engine::core::Name;

namespace {
	constexpr CellBalanceSettings SETTINGS{.BudgetMilliseconds = 10.0f};

	CellLoad
	Load(int32_t x, float milliseconds, uint64_t beside, bool resting = false, uint32_t players = 0) {
		return {{x, 0, 0}, milliseconds, players, resting, beside};
	}

	// A town of sixteen cells in a row, cut in the middle, and the people in it.
	struct Town {
		static constexpr int32_t CELLS = 16;
		CellTable Table = *CellTable::Create(Name("Town"), *ParseCellSplit("x:0"));
		CellBalanceState State;
		std::vector<CellBalanceMove> Moves;
		std::vector<uint64_t> MovedAt;

		// What both shards would report with these places, in cells.
		std::vector<ShardLoad> Loads(const std::vector<float> &people) const {
			std::map<int32_t, uint32_t> crowd;
			for (const float at : people)
				crowd[static_cast<int32_t>(std::floor(at))]++;
			std::vector<ShardLoad> loads(2);
			for (uint32_t shard = 0; shard < 2; shard++) {
				loads[shard].World = Table.NameOf(shard).Text();
				loads[shard].Milliseconds = 1.0f;
				for (int32_t x = -CELLS / 2; x < CELLS / 2; x++) {
					if (Table.OwnerOf({x, 0, 0}).Shard != shard) continue;
					const uint32_t players = crowd.contains(x) ? crowd.at(x) : 0;
					const float cost = 0.02f + 0.1f * static_cast<float>(players);
					loads[shard].Milliseconds += cost;
					const bool border = Table.OwnerOf({x - 1, 0, 0}).Shard != shard ||
										Table.OwnerOf({x + 1, 0, 0}).Shard != shard;
					if (border)
						loads[shard].Cells.push_back(
							Load(x, cost, 1ull << (1 - shard), players == 0, players)
						);
				}
			}
			return loads;
		}

		void Report(const std::vector<float> &people, uint64_t tick) {
			const auto loads = Loads(people);
			NoteLoads(State, SETTINGS, loads, tick);
			const auto move = DecideCellMove(Table, SETTINGS, State, loads, tick);
			if (!move) return;
			NoteMove(State, *move, tick);
			REQUIRE(Table.OwnerOf(move->Unit).Shard == move->From);
			REQUIRE(Table.Move(move->Unit, Table.OwnerOf(move->Unit).Epoch, move->To) == CellMove::Moved);
			Moves.push_back(*move);
			MovedAt.push_back(tick);
		}
	};

	// A hundred and fifty people who start in the west and walk east and back, a cell in
	// twenty seconds, each a little beside the others.
	Town Walk() {
		Town town;
		for (uint64_t tick = 0; tick < 20 * 60 * 60; tick += cell_balance_limits::REPORT_TICKS) {
			const float seconds = static_cast<float>(tick) / 60.0f;
			const float turn = std::fmod(seconds / 20.0f, 24.0f);
			const float lead = -7.0f + (turn < 12.0f ? turn : 24.0f - turn);
			std::vector<float> people;
			for (int person = 0; person < 150; person++)
				people.push_back(lead + static_cast<float>(person * 37 % 150) / 75.0f);
			town.Report(people, tick);
		}
		return town;
	}
}

TEST_CASE("a shard over budget gives one cell to a neighbour with room", "[world][shards][balance]") {
	const CellTable table = *CellTable::Create(Name("Town"), *ParseCellSplit("x:0,8"));
	CellBalanceState state;
	std::vector<ShardLoad> loads(3);
	for (uint32_t shard = 0; shard < 3; shard++)
		loads[shard].World = table.NameOf(shard).Text();
	loads[0].Milliseconds = 3.0f;
	loads[1].Milliseconds = 14.0f;
	loads[2].Milliseconds = 2.0f;
	loads[1].Cells = {
		Load(0, 3.0f, 0b001, false, 4),
		Load(7, 2.5f, 0b100, false, 1),
		Load(3, 5.0f, 0),
		Load(1, 0.1f, 0b001, true)
	};
	const auto decide = [&](uint64_t tick) {
		NoteLoads(state, SETTINGS, loads, tick);
		return DecideCellMove(table, SETTINGS, state, loads, tick);
	};

	// Not at once, and not when it was well in between.
	CHECK_FALSE(decide(60));
	CHECK_FALSE(decide(600));
	loads[1].Milliseconds = 9.0f;
	CHECK_FALSE(decide(630));
	loads[1].Milliseconds = 14.0f;
	CHECK_FALSE(decide(660));
	CHECK_FALSE(decide(1'259));
	// The one that costs most of those at a border. Nobody can take the one inside.
	CHECK(decide(1'260) == CellBalanceMove{{0, 0, 0}, 1, 0});
	// One that rests goes first, as long as it is worth a move.
	loads[1].Cells[1].Resting = true;
	CHECK(decide(1'320) == CellBalanceMove{{7, 0, 0}, 1, 2});
	// Nobody near has room for it.
	loads[2].Milliseconds = 5.5f;
	CHECK(decide(1'380) == CellBalanceMove{{0, 0, 0}, 1, 0});
	loads[0].Milliseconds = 4.6f;
	CHECK_FALSE(decide(1'440));
	loads[0].Milliseconds = 3.0f;
	// A shard that says nothing takes nothing.
	const std::string home = std::exchange(loads[0].World, "");
	CHECK_FALSE(decide(1'500));
	loads[0].World = home;

	const auto move = decide(1'560);
	REQUIRE(move);
	NoteMove(state, *move, 1'560);
	CHECK_FALSE(decide(1'620));
	// Long enough over budget again, but that cell stays where it is.
	loads[2].Milliseconds = 2.0f;
	CHECK(decide(2'280) == CellBalanceMove{{7, 0, 0}, 1, 2});
	CHECK(decide(1'560 + SETTINGS.HoldTicks) == CellBalanceMove{{7, 0, 0}, 1, 2});
	loads[1].Cells[1].Resting = false;
	CHECK(decide(1'620 + SETTINGS.HoldTicks) == CellBalanceMove{{0, 0, 0}, 1, 0});

	// Off unless there is a budget.
	CHECK_FALSE(DecideCellMove(table, {}, state, loads, 100'000));
}

TEST_CASE(
	"a crowd that walks across town gives the same moves each time and none back", "[world][shards][balance]"
) {
	const Town first = Walk(), second = Walk();
	REQUIRE_FALSE(first.Moves.empty());
	CHECK(first.Moves == second.Moves);
	CHECK(first.MovedAt == second.MovedAt);
	for (size_t at = 0; at < first.Moves.size(); at++) {
		INFO(
			"cell " << first.Moves[at].Unit.X << " from " << first.Moves[at].From << " at "
					<< first.MovedAt[at]
		);
		for (size_t before = 0; before < at; before++)
			if (first.Moves[before].Unit == first.Moves[at].Unit)
				CHECK(first.MovedAt[at] - first.MovedAt[before] >= SETTINGS.HoldTicks);
		if (at > 0) CHECK(first.MovedAt[at] - first.MovedAt[at - 1] >= SETTINGS.OverTicks);
	}
}

TEST_CASE("what shards report is read back or refused whole", "[world][shards][balance]") {
	const std::vector<ShardLoad> told{
		{"Town", 12.5f, {Load(-1, 4.0f, 2, false, 3), Load(-2, 0.0f, 6, true)}},
		{"Town~1", 0.0f, {}},
	};
	ByteWriter writer;
	REQUIRE(WriteShardLoads(writer, told));
	std::vector<ShardLoad> read;
	{
		ByteReader reader(writer.Bytes());
		REQUIRE(ReadShardLoads(reader, read));
		CHECK(reader.AtEnd());
		CHECK(read == told);
	}
	for (size_t size = 0; size < writer.Size(); size++) {
		ByteReader reader(writer.Bytes().first(size));
		CHECK_FALSE(ReadShardLoads(reader, read));
		CHECK(read == told);
	}
	const auto refused = [&](const std::vector<ShardLoad> &loads) {
		ByteWriter bad;
		if (!WriteShardLoads(bad, loads)) return true;
		ByteReader reader(bad.Bytes());
		return !ReadShardLoads(reader, read);
	};
	CHECK(refused({{"Town", std::numeric_limits<float>::quiet_NaN(), {}}}));
	CHECK(refused({{"Town", -1.0f, {}}}));
	CHECK(refused({{"", 1.0f, {}}}));
	CHECK(refused({{"Town", 1.0f, {Load(0, std::numeric_limits<float>::infinity(), 0)}}}));
	CHECK(refused({{"Town", 1.0f, std::vector<CellLoad>(cell_balance_limits::CELLS + 1)}}));
	CHECK(refused(std::vector<ShardLoad>(cell_table_limits::SHARDS + 1, ShardLoad{"Town", 1.0f, {}})));
}
