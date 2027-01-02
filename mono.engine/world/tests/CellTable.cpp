#include <engine/core/Bytes.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/CellTable.hpp>

#include <catch2/catch_test_macros.hpp>

#include <vector>

TEST_SUITE_ID("engine.world.celltable")
TEST_DEPENDS("engine.world.cellgrid")
TEST_TIER("fast")

using engine::core::ByteReader;
using engine::core::ByteWriter;
using engine::core::Name;
using namespace engine::world;

namespace {
	std::vector<std::byte> Bytes(const CellTable &table) {
		ByteWriter writer;
		table.Write(writer);
		return {writer.Bytes().begin(), writer.Bytes().end()};
	}

	// Comes back as it was, and only whole.
	void CheckBytes(const CellTable &table) {
		const std::vector<std::byte> bytes = Bytes(table);
		ByteReader reader(bytes);
		const auto read = CellTable::Read(reader);
		REQUIRE(read.has_value());
		CHECK(reader.AtEnd());
		CHECK(*read == table);
		CHECK(Bytes(*read) == bytes);
		for (size_t cut = 0; cut < bytes.size(); cut++) {
			ByteReader truncated{std::span(bytes).first(cut)};
			CHECK_FALSE(CellTable::Read(truncated).has_value());
		}
		// Whatever is flipped, what comes back is a table or nothing.
		for (size_t at = 0; at < bytes.size(); at++) {
			std::vector<std::byte> damaged = bytes;
			damaged[at] ^= std::byte{0xFF};
			ByteReader hostile(damaged);
			if (const auto accepted = CellTable::Read(hostile))
				CHECK(Bytes(*accepted).size() <= bytes.size() + 8);
		}
	}
}

TEST_CASE("an operator's split gives every cell one shard", "[world][shards]") {
	for (const char *bad : {"", "x", "x:", "w:0", "x:0,", "x:,0", "x:2,2", "x:3,1", "x:0 ", "x:99999999"})
		CHECK_FALSE(ParseCellSplit(bad).has_value());
	std::string many = "x:0";
	for (int cut = 1; cut < 64; cut++)
		many += "," + std::to_string(cut);
	CHECK_FALSE(ParseCellSplit(many).has_value());

	const auto split = ParseCellSplit("z:-4,12");
	REQUIRE(split.has_value());
	const auto table = CellTable::Create(Name("Town"), *split);
	REQUIRE(table.has_value());
	CHECK(table->ShardCount() == 3);
	CHECK(table->OwnerOf({100, 100, -5}).Shard == 0);
	CHECK(table->OwnerOf({0, 0, -4}).Shard == 1);
	CHECK(table->OwnerOf({0, 0, 11}).Shard == 1);
	CHECK(table->OwnerOf({0, 0, 12}).Shard == 2);

	CHECK(table->NameOf(0) == Name("Town"));
	CHECK(table->NameOf(2) == Name("Town~2"));
	CHECK_FALSE(table->NameOf(3).IsValid());
	CHECK(table->ShardOf(Name("Town")) == 0);
	CHECK(table->ShardOf(Name("Town~1")) == 1);
	for (const char *other : {"Town~0", "Town~3", "Town~01", "Town~", "Town~1x", "City~1", "~1"})
		CHECK_FALSE(table->ShardOf(Name(other)).has_value());
	CHECK(ShardedWorldOf("Town~2") == "Town");
	CHECK(ShardedWorldOf("Town~x") == "Town~x");
	CHECK_FALSE(CellTable::Create(Name("Town~1"), *split).has_value());
}

TEST_CASE("a moved cell has one owner and an old decision about it is refused", "[world][shards]") {
	CellTable table = *CellTable::Create(Name("Town"), *ParseCellSplit("x:0"));
	const CellUnit unit{3, 0, 1};
	REQUIRE(table.OwnerOf(unit) == CellOwner{1, 0});
	CHECK(table.Move(unit, 0, 1) == CellMove::Refused);
	CHECK(table.Move(unit, 0, 2) == CellMove::Refused);
	CHECK(table.Move(unit, 1, 0) == CellMove::Stale);
	CHECK(table.Revision() == 1);

	REQUIRE(table.Move(unit, 0, 0) == CellMove::Moved);
	CHECK(table.OwnerOf(unit) == CellOwner{0, 1});
	CHECK(table.Revision() == 2);
	// The same decision again, late, and one from before the move.
	CHECK(table.Move(unit, 0, 0) == CellMove::Stale);
	CHECK(table.Move(unit, 0, 1) == CellMove::Stale);
	REQUIRE(table.Move(unit, 1, 1) == CellMove::Moved);
	CHECK(table.OwnerOf(unit) == CellOwner{1, 2});
	REQUIRE(table.Move({-7, 2, 0}, 0, 1) == CellMove::Moved);
	CHECK(table.OwnerOf({-6, 2, 0}).Shard == 0);

	CheckBytes(table);
}

TEST_CASE("a group is one shard's, the one its centre is in", "[world][shards]") {
	const auto box = [](float x, float y, float half) {
		return CellVolume{engine::core::CFrame(engine::core::Vector3{x, y, 5.0f}), {half, 5.0f, 5.0f}, false};
	};
	const CellGrid grid{{10.0f, 10.0f, 10.0f}, {}};
	// Over the cut from either side, one inside another, one off the grid.
	const CellSpace space(
		grid,
		{{2, box(-1.0f, 5.0f, 30.0f)},
		 {7, box(1.0f, 5.0f, 30.0f)},
		 {9, box(-1.0f, 5.0f, 2.0f)},
		 {4, box(1e30f, 5.0f, 2.0f)}}
	);
	// Whichever way the world is cut, a group's own coordinate has no say.
	for (const char *split : {"x:0", "y:1", "z:1"}) {
		CellTable table = *CellTable::Create(Name("Town"), *ParseCellSplit(split));
		const uint32_t east = split[0] == 'x' ? 1 : 0;
		INFO(split);
		CHECK(table.OwnerOf(GroupCell(7)) == CellOwner{0, 0});
		CHECK(table.OwnerOf(GroupCell(7), space) == CellOwner{east, 0});
		REQUIRE(table.PlaceGroups(space));
		CHECK(table.OwnerOf(GroupCell(2)) == CellOwner{0, 0});
		CHECK(table.OwnerOf(GroupCell(7)) == CellOwner{east, 0});
		CHECK(table.OwnerOf(GroupCell(9)) == CellOwner{0, 0});
		CHECK(table.OwnerOf(GroupCell(4)) == CellOwner{0, 0});
	}

	CellTable table = *CellTable::Create(Name("Town"), *ParseCellSplit("x:0"));
	const CellTable bare = table;
	REQUIRE(table.PlaceGroups(space));
	CHECK_FALSE(table == bare);
	// A script moved one and made another. What was placed stays.
	const CellSpace later(grid, {{2, box(40.0f, 5.0f, 3.0f)}, {11, box(40.0f, 5.0f, 2.0f)}});
	CHECK_FALSE(table.PlaceGroups(later));
	CHECK(table.OwnerOf(GroupCell(2), later).Shard == 0);
	CHECK(table.OwnerOf(GroupCell(11), later).Shard == 1);
	// Moves as a whole, and by the same rules as a cell.
	CHECK(table.Move(GroupCell(7), 0, 1) == CellMove::Refused);
	REQUIRE(table.Move(GroupCell(7), 0, 0) == CellMove::Moved);
	CHECK(table.OwnerOf(GroupCell(7), space) == CellOwner{0, 1});
	CHECK_FALSE(table.PlaceGroups(space));
	CheckBytes(table);
}

TEST_CASE("a shard is found by text from outside, which is not kept", "[world][shards]") {
	const CellTable table = *CellTable::Create(Name("Town"), *ParseCellSplit("x:0"));
	CHECK(table.ShardNamed("Town") == 0);
	CHECK(table.ShardNamed("Town~1") == 1);
	for (const char *other : {"", "Town~2", "Town~", "a name nobody made~1", "a name nobody made"}) {
		INFO(other);
		CHECK_FALSE(table.ShardNamed(other));
	}
	CHECK_FALSE(Name::Exists("a name nobody made~1"));
	CHECK_FALSE(Name::Exists("a name nobody made"));
	CHECK_FALSE(CellTable().ShardNamed("Town"));
}
