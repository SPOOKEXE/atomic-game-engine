// Which cells are wanted, in what order, and that the answer depends on the
// rows and not on how they arrived.

#include <engine/testing/Suite.hpp>
#include <engine/world/CellDemand.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <random>
#include <string>

TEST_SUITE_ID("engine.world.celldemand")
TEST_DEPENDS("engine.world.cellgrid")

using namespace engine::world;
using engine::core::Name;
using engine::core::Vector3;

namespace {
	// A strip of cells along X, one every 64 metres, from -32 to 31.
	struct Strip {
		CellGrid Grid{{64.0f, 64.0f, 64.0f}};
		std::vector<DeclaredCell> Cells;
		CellIndex Index;
		std::vector<uint8_t> Wanted;
		std::vector<CellDemand> Demand;
		CellDemandResolver Resolver;

		Strip() {
			std::vector<CellCoordinate> coordinates;
			for (int32_t x = -32; x < 32; ++x) {
				coordinates.push_back({x, 0, 0});
				Cells.push_back({.Coordinate = {x, 0, 0}});
			}
			REQUIRE(Index.Build(coordinates));
			Wanted.resize(Cells.size());
		}

		DemandReport
		Step(std::vector<InterestSource> sources, std::vector<DirectDemand> direct = {}, uint64_t tick = 0) {
			const DemandReport report =
				Resolver.Resolve(Grid, Index, Cells, sources, direct, Wanted, tick, Demand);
			std::fill(Wanted.begin(), Wanted.end(), uint8_t{0});
			for (const CellDemand &row : Demand)
				Wanted[row.Cell] = 1;
			return report;
		}

		const CellDemand *At(int32_t x) const {
			const auto found = std::find_if(Demand.begin(), Demand.end(), [&](const CellDemand &row) {
				return Cells[row.Cell].Coordinate.X == x;
			});
			return found == Demand.end() ? nullptr : &*found;
		}
	};

	InterestSource Camera(float x) {
		InterestSource source;
		source.Name = Name("camera");
		source.Position = {x, 32.0f, 32.0f};
		source.NearRange = 10.0f;
		source.EnterRange = 100.0f;
		source.LeaveRange = 160.0f;
		return source;
	}
}

TEST_CASE("a source wants the cells in range and lets them go further out", "[world][streaming]") {
	Strip strip;
	// Standing at 32 in cell 0: cells 1 and 2 start 32 and 96 metres away.
	strip.Step({Camera(32.0f)});
	REQUIRE(strip.Demand.size() == 5);
	CHECK(strip.At(0)->Class == CellPriority::NearSafety);
	CHECK(strip.At(1)->Class == CellPriority::CameraVisible);
	CHECK(strip.At(0)->Distance == 0.0f);
	CHECK(strip.At(3) == nullptr);
	// Distance is to the box, so the order is nearest box first.
	CHECK(strip.Cells[strip.Demand.front().Cell].Coordinate.X == 0);

	// Stepping back and forth over a face changes nothing that is loaded.
	strip.Step({Camera(60.0f)});
	const size_t settled = strip.Demand.size();
	for (int step = 0; step < 8; ++step) {
		strip.Step({Camera(step % 2 == 0 ? 66.0f : 60.0f)});
		CHECK(strip.Demand.size() == settled);
	}
	// Past the leave range it does go.
	strip.Step({Camera(60.0f + 64.0f * 4.0f)});
	CHECK(strip.At(-2) == nullptr);

	// A camera asks for presentation. It never asks for simulation, and a
	// character that wants the same cell does not lose its needs to it.
	InterestSource character = Camera(32.0f);
	character.Name = Name("character");
	character.Kind = InterestKind::Character;
	character.Class = CellPriority::Gameplay;
	character.Needs = CellNeed::Simulation | CellNeed::Collision;
	strip.Step({Camera(32.0f), character});
	const CellDemand *shared = strip.At(1);
	REQUIRE(shared != nullptr);
	CHECK(shared->Class == CellPriority::Gameplay);
	CHECK(Includes(shared->Needs, CellNeed::Presentation));
	CHECK(Includes(shared->Needs, CellNeed::Simulation));
	CHECK(shared->HasReason(InterestKind::Camera));
	CHECK(shared->HasReason(InterestKind::Character));
	CHECK(shared->Sources == 2);
	strip.Step({Camera(32.0f)});
	for (const CellDemand &row : strip.Demand)
		CHECK_FALSE(Includes(row.Needs, CellNeed::Simulation));
}

TEST_CASE("urgency outranks distance and bias only settles a tie", "[world][streaming]") {
	Strip strip;
	InterestSource looking = Camera(32.0f);
	looking.Forward = {1.0f, 0.0f, 0.0f};
	looking.ConeCosine = 0.7f;
	looking.EnterRange = 400.0f;
	looking.LeaveRange = 400.0f;
	strip.Cells[32 - 4].PriorityBias = 5.0f;
	strip.Step({looking});
	CHECK(strip.At(3)->Class == CellPriority::CameraVisible);
	CHECK(strip.At(-3)->Class == CellPriority::Speculative);
	// Equal distance either side of the eye in the same class needs the bias.
	looking.ConeCosine = -1.0f;
	strip.Step({looking});
	const auto order = [&](int32_t x) {
		return std::distance(
			strip.Demand.begin(),
			std::find_if(strip.Demand.begin(), strip.Demand.end(), [&](const auto &row) {
				return strip.Cells[row.Cell].Coordinate.X == x;
			})
		);
	};
	CHECK(order(-4) < order(4));
	CHECK(order(-3) < order(3));
	CHECK(order(3) < order(-4));

	// Running along X pulls the cells ahead in, ones the range does not reach.
	InterestSource running = Camera(32.0f);
	running.Velocity = {200.0f, 0.0f, 0.0f};
	running.HorizonSeconds = 2.0f;
	strip.Wanted.assign(strip.Cells.size(), 0);
	strip.Step({running});
	REQUIRE(strip.At(6) != nullptr);
	CHECK(strip.At(6)->Class == CellPriority::NearSafety);
	CHECK(strip.At(-4) == nullptr);

	// A demand that is not a distance joins the same list.
	strip.Step({}, {{.Cell = 0, .Kind = InterestKind::Portal, .Class = CellPriority::PortalView}});
	REQUIRE(strip.Demand.size() == 1);
	CHECK(strip.Demand.front().HasReason(InterestKind::Portal));
}

TEST_CASE("hostile and excess sources are refused without moving the rest", "[world][streaming]") {
	Strip strip;
	InterestSource expired = Camera(32.0f);
	expired.ExpiryTick = 9;
	InterestSource nan = Camera(32.0f);
	nan.Velocity.X = std::numeric_limits<float>::quiet_NaN();
	InterestSource endless = Camera(32.0f);
	endless.EnterRange = 1e30f;
	const DemandReport refused = strip.Step({expired, nan, endless}, {{.Cell = 9'999}}, 10);
	CHECK(refused.RefusedSources == 3);
	CHECK(strip.Demand.empty());
	CHECK(strip.Step({expired}, {}, 9).RefusedSources == 0);

	// The same rows in any order, against the same history, are the same list.
	std::mt19937 random(11);
	std::uniform_real_distribution<float> place(-2'000.0f, 2'000.0f);
	std::vector<InterestSource> crowd;
	for (size_t source = 0; source < cell_limits::INTEREST_SOURCES + 50; ++source) {
		InterestSource row = Camera(place(random));
		row.Name = Name("crowd" + std::to_string(source));
		row.EnterRange = row.LeaveRange = 5.0f;
		row.NearRange = 0.0f;
		row.Class = source % 3 == 0 ? CellPriority::Gameplay : CellPriority::CameraVisible;
		crowd.push_back(row);
	}
	const std::vector<uint8_t> history(strip.Cells.size(), 0);
	std::vector<CellDemand> first;
	for (int round = 0; round < 4; ++round) {
		std::vector<CellDemand> demand;
		const DemandReport report =
			strip.Resolver.Resolve(strip.Grid, strip.Index, strip.Cells, crowd, {}, history, 0, demand);
		CHECK(report.RefusedSources == 50);
		if (round == 0) first = demand;
		REQUIRE(demand.size() == first.size());
		for (size_t row = 0; row < demand.size(); ++row) {
			CHECK(demand[row].Cell == first[row].Cell);
			CHECK(demand[row].Class == first[row].Class);
			CHECK(demand[row].Distance == first[row].Distance);
			CHECK(demand[row].Sources == first[row].Sources);
		}
		std::shuffle(crowd.begin(), crowd.end(), random);
	}

	// A range over more cells than one source may hold keeps the near ones.
	std::vector<CellCoordinate> plane;
	std::vector<DeclaredCell> declared;
	for (int32_t x = -50; x < 50; ++x)
		for (int32_t z = -50; z < 50; ++z) {
			plane.push_back({x, 0, z});
			declared.push_back({.Coordinate = {x, 0, z}});
		}
	CellIndex index;
	REQUIRE(index.Build(plane));
	InterestSource wide = Camera(0.0f);
	wide.Position = {0.0f, 0.0f, 0.0f};
	wide.EnterRange = wide.LeaveRange = 10'000.0f;
	std::vector<CellDemand> demand;
	const DemandReport report =
		strip.Resolver.Resolve(strip.Grid, index, declared, std::span(&wide, 1), {}, {}, 0, demand);
	CHECK(report.ClippedSources == 1);
	CHECK(demand.size() <= cell_limits::CELLS_PER_SOURCE);
	CHECK(demand.size() > 1'000);
	CHECK(demand.front().Distance == 0.0f);
}

TEST_CASE("eviction lets go of the cheapest loss first", "[world][streaming]") {
	std::vector<EvictionCandidate> candidates{
		{.Cell = 5, .Class = EvictionClass::Cooled, .LastDemandedTick = 1},
		{.Cell = 4, .Class = EvictionClass::Presentation, .LastDemandedTick = 9},
		{.Cell = 3,
		 .Class = EvictionClass::Presentation,
		 .LastDemandedTick = 3,
		 .RebuildBytes = 10,
		 .Bytes = 1},
		{.Cell = 2,
		 .Class = EvictionClass::Presentation,
		 .LastDemandedTick = 3,
		 .RebuildBytes = 10,
		 .Bytes = 8},
		{.Cell = 1, .Class = EvictionClass::Superseded, .LastDemandedTick = 99},
		{.Cell = 0,
		 .Class = EvictionClass::Presentation,
		 .LastDemandedTick = 3,
		 .RebuildBytes = 10,
		 .Bytes = 8},
	};
	SortEvictions(candidates);
	std::string order;
	for (const EvictionCandidate &candidate : candidates)
		order += std::to_string(candidate.Cell);
	CHECK(order == "102345");
}

TEST_CASE("a cell is wanted for what reaches out of it", "[world][streaming]") {
	const CellGrid grid{{10.0f, 10.0f, 10.0f}};
	const std::vector<CellReach> reaches{{2, {{0, 0, 0}, {9, 0, 0}}}};
	InterestSource eye;
	eye.Name = Name("eye");
	eye.Position = {105.0f, 5.0f, 5.0f};
	eye.EnterRange = 8.0f;
	eye.LeaveRange = 30.0f;
	std::vector<DirectDemand> demand;
	AppendReachDemand(grid, reaches, std::span(&eye, 1), {}, 0, demand);
	REQUIRE(demand.size() == 1);
	CHECK(demand[0].Cell == 2);
	CHECK(demand[0].Distance == 5.0f);
	CHECK(demand[0].Class == CellPriority::CameraVisible);

	// Out of the enter range it starts for nobody and stays for who holds it.
	eye.Position.X = 120.0f;
	demand.clear();
	AppendReachDemand(grid, reaches, std::span(&eye, 1), {}, 0, demand);
	CHECK(demand.empty());
	const std::vector<uint8_t> held{0, 0, 1};
	AppendReachDemand(grid, reaches, std::span(&eye, 1), held, 0, demand);
	CHECK(demand.size() == 1);
}
