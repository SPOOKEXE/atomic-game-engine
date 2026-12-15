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
