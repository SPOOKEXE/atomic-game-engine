// Where a position lands on the grid and what that cell is called.

#include <engine/testing/Suite.hpp>
#include <engine/world/CellGrid.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>
#include <string>

TEST_SUITE_ID("engine.world.cellgrid")

using engine::core::AABB;
using engine::core::Vector3;
using engine::world::CellCoordinate;
using engine::world::CellGrid;
using engine::world::CellIndex;
using engine::world::CellNameOf;
using engine::world::CellSpan;
using engine::world::ParseCellName;

TEST_CASE("a position belongs to exactly one cell on both sides of the origin", "[world][streaming]") {
	// An edge with no exact binary form, so a face is a rounded float and the
	// division alone is not enough to place it.
	const CellGrid grid{{0.1f * 1'000.0f / 3.0f, 64.0f, 16.0f}};
	REQUIRE(grid.IsValid());

	for (int32_t index = -2'000; index <= 2'000; ++index) {
		const CellCoordinate cell{index, index, -index};
		const AABB bounds = grid.BoundsOf(cell);
		// A face belongs to the cell on its positive side.
		CHECK(grid.CoordinateOf(bounds.Minimum) == cell);
		CHECK(grid.CoordinateOf(bounds.Centre()) == cell);
		const Vector3 below{
			std::nextafter(bounds.Minimum.X, -1e9f),
			std::nextafter(bounds.Minimum.Y, -1e9f),
			std::nextafter(bounds.Minimum.Z, -1e9f)
		};
		CHECK(grid.CoordinateOf(below) == CellCoordinate{index - 1, index - 1, -index - 1});
		// A cell's own box is that cell and not its neighbours.
		CHECK(grid.SpanOf(bounds) == CellSpan{cell, cell});
	}

	const float infinite = std::numeric_limits<float>::infinity();
	const float nan = std::numeric_limits<float>::quiet_NaN();
	CHECK_FALSE(grid.CoordinateOf({nan, 0.0f, 0.0f}));
	CHECK_FALSE(grid.CoordinateOf({0.0f, -infinite, 0.0f}));
	CHECK_FALSE(grid.CoordinateOf({1e30f, 0.0f, 0.0f}));
	CHECK_FALSE(grid.SpanOf({{1.0f, 0.0f, 0.0f}, {-1.0f, 0.0f, 0.0f}}));
	CHECK_FALSE(grid.SpanOf({{0.0f, 0.0f, 0.0f}, {infinite, 0.0f, 0.0f}}));
	CHECK_FALSE(CellGrid{{nan, 64.0f, 64.0f}}.IsValid());
	CHECK_FALSE(CellGrid{{1.0f, 64.0f, 64.0f}}.IsValid());

	// Touching three cells along X takes the two partly covered ones too.
	const CellGrid even{{64.0f, 64.0f, 64.0f}};
	const auto span = even.SpanOf({{-65.0f, 0.0f, 1.0f}, {1.0f, 64.0f, 2.0f}});
	REQUIRE(span);
	CHECK(*span == CellSpan{{-2, 0, 0}, {0, 0, 0}});
	CHECK(span->Count() == 3);
	CHECK(CellSpan{{0, 0, 0}, {-1, 0, 0}}.Count() == 0);
}

TEST_CASE("a canonical cell name has one spelling", "[world][streaming]") {
	CHECK(CellNameOf("Rings", {-12, 0, 7}) == "Rings/cell/-12/0/7");
	// A world may be called anything, so the parse starts from the right.
	for (const std::string world : {"Rings", "a/cell/1/2/3", "with space", "\xe4\xb8\x96\xe7\x95\x8c"}) {
		const CellCoordinate cell{-1'048'576, 0, 1'048'576};
		const std::string name = CellNameOf(world, cell);
		const auto parsed = ParseCellName(name);
		REQUIRE(parsed);
		CHECK(parsed->World == world);
		CHECK(parsed->Coordinate == cell);
	}

	for (const char *refused :
		 {"",
		  "Rings",
		  "/cell/1/2/3",
		  "Rings/cell/1/2",
		  "Rings/cell/1/2/3/4",
		  "Rings/cell/+1/2/3",
		  "Rings/cell/01/2/3",
		  "Rings/cell/-0/2/3",
		  "Rings/cell/ 1/2/3",
		  "Rings/cell/1/2/3 ",
		  "Rings/cell/1048577/0/0",
		  "Rings/cell/99999999999/0/0"})
		CHECK_FALSE(ParseCellName(refused));
	CHECK(CellNameOf("", {}).empty());
	CHECK(CellNameOf(std::string(300, 'w'), {}).empty());
	CHECK(CellNameOf("Rings", {1'048'577, 0, 0}).empty());
}

TEST_CASE("a span query finds what is declared and nothing else", "[world][streaming]") {
	std::mt19937 random(7);
	std::uniform_int_distribution<int32_t> axis(-9, 9);
	std::vector<CellCoordinate> declared;
	for (int attempt = 0; attempt < 600; ++attempt) {
		const CellCoordinate cell{axis(random), axis(random), axis(random)};
		if (std::find(declared.begin(), declared.end(), cell) == declared.end()) declared.push_back(cell);
	}
	CellIndex index;
	REQUIRE(index.Build(declared));

	for (int attempt = 0; attempt < 200; ++attempt) {
		CellSpan span{{axis(random), axis(random), axis(random)}, {}};
		// Small spans walk rows and large ones walk the list. Both are checked.
		const int32_t reach = attempt % 2 == 0 ? 1 : 12;
		span.Maximum = {span.Minimum.X + reach, span.Minimum.Y + reach, span.Minimum.Z + reach};
		std::vector<uint32_t> found;
		REQUIRE(index.Query(span, found, declared.size()));
		std::sort(found.begin(), found.end());
		std::vector<uint32_t> expected;
		for (uint32_t position = 0; position < declared.size(); ++position)
			if (span.Contains(declared[position])) expected.push_back(position);
		CHECK(found == expected);
		std::vector<uint32_t> bounded;
		if (!expected.empty()) {
			CHECK_FALSE(index.Query(span, bounded, expected.size() - 1));
			CHECK(bounded.size() == expected.size() - 1);
		}
	}
	for (uint32_t position = 0; position < declared.size(); ++position)
		CHECK(index.Find(declared[position]) == position);
	CHECK_FALSE(index.Find({100, 0, 0}));

	// Built one at a time and in part taken away again, it is the same index.
	CellIndex grown;
	for (uint32_t position = 0; position < declared.size(); ++position)
		REQUIRE(grown.Insert(declared[position], position));
	CHECK_FALSE(grown.Insert(declared.front(), 0));
	CHECK_FALSE(grown.Insert({engine::world::cell_limits::COORDINATE + 1, 0, 0}, 0));
	for (uint32_t position = 0; position < declared.size(); position += 2)
		grown.Erase(declared[position]);
	grown.Erase({100, 0, 0});
	for (uint32_t position = 0; position < declared.size(); ++position)
		CHECK(grown.Find(declared[position]) == (position % 2 == 0 ? std::nullopt : std::optional(position)));

	declared.push_back(declared.front());
	CHECK_FALSE(index.Build(declared));
	CHECK(index.Size() == 0);
}
