// Who owns a position, and what a placed region touches.

#include <engine/testing/Suite.hpp>
#include <engine/world/CellDemand.hpp>
#include <engine/world/CellGrid.hpp>
#include <engine/world/CellSpace.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <numbers>
#include <vector>

TEST_SUITE_ID("engine.world.cellspace")
TEST_DEPENDS("engine.world.celldemand")

using engine::core::AABB;
using engine::core::CFrame;
using engine::core::Vector3;
using namespace engine::world;

namespace {
	constexpr CellGrid GRID{{10.0f, 10.0f, 10.0f}, {}};

	CellVolume Box(const Vector3 &at, const Vector3 &half) {
		return {CFrame(at), half, false};
	}
}

TEST_CASE("the smallest group owns a position, and the grid what is in none", "[world][streaming]") {
	const float nothing = std::numeric_limits<float>::quiet_NaN();
	const CellSpace space(
		GRID,
		{{7, Box({50.0f, 5.0f, 5.0f}, {20.0f, 5.0f, 5.0f})},
		 // A vault in it, and one just as large with a lower number.
		 {9, Box({50.0f, 5.0f, 5.0f}, {2.0f, 2.0f, 2.0f})},
		 {3, Box({52.0f, 5.0f, 5.0f}, {2.0f, 2.0f, 2.0f})},
		 // None of these is one.
		 {3, Box({}, {100.0f, 100.0f, 100.0f})},
		 {0, Box({}, {100.0f, 100.0f, 100.0f})},
		 {5, Box({}, {0.0f, 1.0f, 1.0f})},
		 {6, Box({nothing, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f})}}
	);
	REQUIRE(space.Groups().size() == 3);
	CHECK(space.Groups().front().Number == 3);
	CHECK(space.OwnerOf({35.0f, 5.0f, 5.0f}) == GroupCell(7));
	CHECK(space.OwnerOf({48.5f, 5.0f, 5.0f}) == GroupCell(9));
	CHECK(space.OwnerOf({51.0f, 5.0f, 5.0f}) == GroupCell(3));
	// The ground above it and the ground beside it stay the grid's.
	CHECK(space.OwnerOf({50.0f, 10.5f, 5.0f}) == CellCoordinate{5, 1, 0});
	CHECK(space.OwnerOf({29.0f, 5.0f, 5.0f}) == CellCoordinate{2, 0, 0});
	CHECK_FALSE(space.OwnerOf({nothing, 5.0f, 5.0f}));

	REQUIRE(space.GroupOf(GroupCell(9)) != nullptr);
	CHECK(space.GroupOf(GroupCell(8)) == nullptr);
	CHECK(space.GroupOf({5, 1, 0}) == nullptr);
	CHECK(space.BoundsOf(GroupCell(7))->Minimum == Vector3{30.0f, 0.0f, 0.0f});
	CHECK(space.BoundsOf({5, 1, 0})->Maximum == Vector3{60.0f, 20.0f, 10.0f});
	CHECK_FALSE(space.BoundsOf(GroupCell(8)));
	CHECK(space.DistanceTo(GroupCell(7), {50.0f, 13.0f, 5.0f}) == Catch::Approx(3.0f));
	CHECK(space == space);
	CHECK_FALSE(space == CellSpace(GRID));

	// A group's cell has a name like any other, and only one spelling.
	CHECK(CellNameOf("Town", GroupCell(7)) == "Town/group/7");
	const auto parsed = ParseCellName("Town/group/7");
	REQUIRE(parsed);
	CHECK((parsed->World == "Town" && parsed->Coordinate == GroupCell(7)));
	for (const char *wrong :
		 {"Town/group/0", "Town/group/07", "Town/group/-1", "Town/group/1048577", "Town/group/"})
		CHECK_FALSE(ParseCellName(wrong));
}

TEST_CASE("a region is the box or the ball it looks like", "[world][streaming]") {
	// Turned an eighth, its corners reach past its sides.
	const CellVolume turned{
		CFrame(Vector3{0.0f, 0.0f, 0.0f}) *
			CFrame::FromAxisAngle({0.0f, 1.0f, 0.0f}, std::numbers::pi_v<float> / 4.0f),
		{10.0f, 2.0f, 10.0f}
	};
	CHECK(turned.Contains({13.0f, 0.0f, 0.0f}));
	CHECK_FALSE(turned.Contains({9.0f, 0.0f, 9.0f}));
	CHECK(turned.Contains({9.0f, 0.0f, 9.0f}, 3.0f));
	CHECK(turned.Bounds().Maximum.X == Catch::Approx(14.142f).margin(0.01f));
	// The corner of the box around it is not in it.
	CHECK_FALSE(turned.Touches(AABB({11.0f, -1.0f, 11.0f}, {14.0f, 1.0f, 14.0f})));
	CHECK(turned.Touches(AABB({12.0f, -1.0f, -1.0f}, {14.0f, 1.0f, 1.0f})));

	const CellVolume ball{CFrame(Vector3{0.0f, 0.0f, 0.0f}), {10.0f, 12.0f, 30.0f}, true};
	CHECK(ball.Contains({0.0f, 10.0f, 0.0f}));
	CHECK_FALSE(ball.Contains({0.0f, 11.0f, 0.0f}));
	CHECK_FALSE(ball.Contains({8.0f, 0.0f, 8.0f}));
	CHECK(ball.DistanceTo({0.0f, 0.0f, 14.0f}) == Catch::Approx(4.0f));
	CHECK_FALSE(ball.Touches(AABB({8.0f, 8.0f, -1.0f}, {9.0f, 9.0f, 1.0f})));
	CHECK(ball.Touches(AABB({6.0f, 6.0f, -1.0f}, {9.0f, 9.0f, 1.0f})));

	CHECK_FALSE(Box({}, {cell_limits::REGION_HALF_EXTENT + 1.0f, 1.0f, 1.0f}).IsValid());
	CHECK_FALSE(Box({}, {1.0f, -1.0f, 1.0f}).IsValid());

	// Whatever comes in through a face stops on it and slides along.
	const CellVolume room = Box({0.0f, 0.0f, 0.0f}, {5.0f, 5.0f, 5.0f});
	Vector3 to{4.0f, 1.0f, 2.0f};
	Vector3 speed{-3.0f, 0.0f, 1.0f};
	CHECK(room.KeepOut({6.0f, 1.0f, 1.0f}, to, speed));
	CHECK((to.X > 5.0f && to.X < 5.1f && to.Y == 1.0f && to.Z == 2.0f));
	CHECK(speed == Vector3{0.0f, 0.0f, 1.0f});
	CHECK_FALSE(room.Contains(to));
	// One inside is not thrown out, and one that stays out is let be.
	to = {3.0f, 0.0f, 0.0f};
	CHECK_FALSE(room.KeepOut({1.0f, 0.0f, 0.0f}, to, speed));
	to = {7.0f, 0.0f, 0.0f};
	CHECK_FALSE(room.KeepOut({6.0f, 0.0f, 0.0f}, to, speed));
	to = {0.0f, 9.0f, 0.0f};
	speed = {0.0f, -5.0f, 0.0f};
	CHECK(ball.KeepOut({0.0f, 10.5f, 0.0f}, to, speed));
	CHECK((to.Y > 10.0f && to.Y < 10.1f && speed.Y == Catch::Approx(0.0f).margin(1e-4f)));
}

TEST_CASE("a region asks for its own cell or for the grid cells it touches", "[world][streaming]") {
	std::vector<DeclaredCell> cells;
	const std::vector<CellCoordinate> places{{0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {9, 0, 0}, GroupCell(4)};
	for (const CellCoordinate &at : places)
		cells.push_back({at});
	CellIndex index;
	REQUIRE(index.Build(places));
	const CellSpace space(GRID, {{4, Box({5.0f, 5.0f, 5.0f}, {2.0f, 2.0f, 2.0f})}});
	// The far cell's contents lean over to here.
	const std::vector<CellReach> reaches{{3, {{2, 0, 0}, {9, 0, 0}}}};

	CellHold ball;
	ball.Number = 1;
	ball.Volume = {CFrame(Vector3{9.0f, 5.0f, 4.0f}), {5.5f, 5.5f, 5.5f}, true};
	std::vector<DirectDemand> asked;
	AppendHoldDemand(space, index, cells, reaches, std::vector{ball}, asked);
	std::vector<uint32_t> found;
	for (const DirectDemand &demand : asked)
		found.push_back(demand.Cell);
	// Its box reaches the diagonal cell, and the ball does not.
	CHECK(found == std::vector<uint32_t>{0, 1});

	ball.Volume.HalfExtent = {12.0f, 12.0f, 12.0f};
	CellHold group;
	group.Number = 4;
	group.Group = true;
	asked.clear();
	AppendHoldDemand(space, index, cells, reaches, std::vector{ball, group}, asked);
	found.clear();
	for (const DirectDemand &demand : asked)
		found.push_back(demand.Cell);
	std::sort(found.begin(), found.end());
	// Only the group itself brings the group.
	CHECK(found == std::vector<uint32_t>{0, 1, 2, 3, 4});
	CHECK(std::count(found.begin(), found.end(), 4u) == 1);
	CHECK_FALSE(HoldsCell(space, ball, GroupCell(4), {GroupCell(4), GroupCell(4)}));
	CHECK(HoldsCell(space, group, GroupCell(4), {GroupCell(4), GroupCell(4)}));
	CHECK_FALSE(HoldsCell(space, group, {0, 0, 0}, {{0, 0, 0}, {0, 0, 0}}));
}
