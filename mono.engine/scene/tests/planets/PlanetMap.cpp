// The baked map of a round body: its grid, its file, and what it is between its cells.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <random>
#include <set>

using namespace engine;
using namespace engine::scene;
using Catch::Approx;

TEST_SUITE_ID("engine.scene.planetmap");
TEST_DEPENDS("engine.scene.planets");
TEST_TIER("fast");

namespace {
	constexpr uint32_t SIDE = 64;
	constexpr size_t CELLS = size_t(PlanetMap::FACES) * SIDE * SIDE;

	PlanetMapAbout About() {
		PlanetMapAbout about;
		about.Side = SIDE;
		about.Radius = 500'000.0f;
		about.Lowest = -8'000.0f;
		about.Highest = 9'000.0f;
		return about;
	}
	PlanetPlace Way(std::mt19937 &random) {
		std::normal_distribution<double> spread;
		const PlanetPlace way{spread(random), spread(random), spread(random)};
		const double length = std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
		return {way[0] / length, way[1] / length, way[2] / length};
	}
	double Dot(const PlanetPlace &a, const PlanetPlace &b) {
		return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
	}

	// Land that is smooth over the whole ball, so what a map makes of it can be known.
	double Land(const PlanetPlace &way) {
		return 3'000.0 * way[0] * way[1] + 2'000.0 * way[2] * way[2] - 1'000.0 * way[1];
	}
	// Folded round the Y axis everywhere, but for the poles.
	uint8_t FoldAt(const PlanetPlace &way, uint32_t face) {
		constexpr std::array<std::array<PlanetPlace, 3>, 6> AXES{{
			{{{1, 0, 0}, {0, 0, -1}, {0, -1, 0}}},
			{{{-1, 0, 0}, {0, 0, 1}, {0, -1, 0}}},
			{{{0, 1, 0}, {1, 0, 0}, {0, 0, 1}}},
			{{{0, -1, 0}, {1, 0, 0}, {0, 0, -1}}},
			{{{0, 0, 1}, {1, 0, 0}, {0, -1, 0}}},
			{{{0, 0, -1}, {-1, 0, 0}, {0, -1, 0}}},
		}};
		if (std::abs(way[1]) > 0.98) return 0;
		const PlanetPlace round{way[2], 0.0, -way[0]};
		const auto &[out, right, down] = AXES[face];
		const double far = Dot(way, out);
		const double x = Dot(round, right) - Dot(way, right) / far * Dot(round, out);
		const double y = Dot(round, down) - Dot(way, down) / far * Dot(round, out);
		const int steps = int(std::lround(std::atan2(y, x) / 3.14159265358979 * 32.0) + 64) % 32;
		return uint8_t(7 << 5 | steps);
	}

	std::shared_ptr<const PlanetMap> Smooth() {
		const auto plain = PlanetMap::Make(About(), std::vector<PlanetCell>(CELLS));
		REQUIRE(plain != nullptr);
		std::vector<PlanetCell> cells(CELLS);
		for (uint32_t cell = 0; cell < CELLS; ++cell) {
			const PlanetPlace way = plain->WayOf(cell);
			cells[cell].Height = uint16_t(std::lround((Land(way) + 8'000.0) / 17'000.0 * 65'535.0));
			cells[cell].Water = way[2] > 0.9 ? PlanetCell::SEA : PlanetCell::NO_WATER;
			cells[cell].Moisture = uint8_t(std::lround(127.5 + 127.5 * way[1]));
			cells[cell].Flow = uint8_t(cell % 200);
			cells[cell].Way = uint8_t((cell % 16) << 4 | cell % 9);
			cells[cell].Fold = FoldAt(way, cell / (SIDE * SIDE));
		}
		return PlanetMap::Make(About(), std::move(cells));
	}

	// The sum a file ends in, made again after a byte of it was changed.
	std::vector<std::byte> Resummed(std::vector<std::byte> bytes) {
		const auto stir = [&](uint64_t &sum, uint64_t word) {
			sum = ((sum << 29 | sum >> 35) ^ word) * 0x9e3779b97f4a7c15ull;
		};
		const size_t count = bytes.size() - 8;
		uint64_t sum = 0x8c1f'36d2'0b7a'94e5ull ^ count;
		for (size_t at = 0; at < count; at += 8) {
			uint64_t word = 0;
			for (size_t index = 0; index < 8 && at + index < count; ++index)
				word |= uint64_t(bytes[at + index]) << (8 * index);
			stir(sum, word);
		}
		sum ^= sum >> 32;
		sum *= 0xd6e8feb86659fd93ull;
		sum ^= sum >> 32;
		for (size_t index = 0; index < 8; ++index)
			bytes[count + index] = std::byte(sum >> (8 * index));
		return bytes;
	}
}

TEST_CASE("the cells of a map cover the ball, and each knows its neighbours", "[planetmap]") {
	const auto map = PlanetMap::Make(About(), std::vector<PlanetCell>(CELLS));
	REQUIRE(map != nullptr);
	const double wide = 0.5 * 3.14159265358979 / SIDE;
	size_t corners = 0;
	for (uint32_t cell = 0; cell < CELLS; ++cell) {
		const PlanetPlace way = map->WayOf(cell);
		REQUIRE(map->CellAt(way) == cell);
		for (uint32_t to = 0; to < 8; ++to) {
			const uint32_t beside = PlanetMap::Beside(SIDE, cell, to);
			if (beside == PlanetMap::NO_CELL) {
				++corners;
				continue;
			}
			REQUIRE(beside < CELLS);
			const double away = std::acos(std::min(Dot(way, map->WayOf(beside)), 1.0)) / wide;
			REQUIRE(away > (to < 4 ? 0.7 : 0.9));
			REQUIRE(away < (to < 4 ? 1.01 : 1.65));
			// Whoever lies beside one has it beside itself.
			bool back = false;
			for (uint32_t from = 0; from < 8; ++from)
				back |= PlanetMap::Beside(SIDE, beside, from) == cell;
			REQUIRE(back);
		}
	}
	CHECK(corners == 24);

	std::set<double> flows;
	for (uint32_t flow = 0; flow < 256; ++flow) {
		CHECK(PlanetMap::FlowCode(PlanetMap::FlowOf(uint8_t(flow))) == flow);
		flows.insert(PlanetMap::FlowOf(uint8_t(flow)));
	}
	CHECK(flows.size() == 256);
}

TEST_CASE("a map is smooth over edges and corners, and its slope is that of its land", "[planetmap]") {
	const auto map = Smooth();
	REQUIRE(map != nullptr);
	const double radius = map->About().Radius;
	std::mt19937 random(5);
	std::uniform_real_distribution<double> any(-1.0, 1.0);
	double worst = 0.0, worstSlope = 0.0, worstBend = 0.0;
	for (int step = 0; step < 6'000; ++step) {
		PlanetPlace way = Way(random);
		// Two of three on an edge or a corner of the cube, or just beside it.
		if (step % 3 != 0) {
			const double near = step % 2 == 0 ? 0.0 : any(random) * 0.02;
			way = {1.0, step % 2 == 0 ? 1.0 : 1.0 + near, step % 3 == 1 ? any(random) : 1.0 - near};
			for (int turn = step % 6; turn > 0; --turn)
				way = {way[2], -way[0], way[1]};
			const double length = std::sqrt(Dot(way, way));
			for (double &axis : way)
				axis /= length;
		}
		const PlanetMapPlace place = map->At(way);
		worst = std::max(worst, std::abs(place.Height - Land(way)));
		CHECK(map->HeightAt(way) == place.Height);
		CHECK(std::abs(Dot(place.Slope, way)) < 1.0e-9);

		// Along any way over the ground, both the height and the slope go on without a step.
		const PlanetPlace other = Way(random);
		const double along = Dot(other, way);
		PlanetPlace over{other[0] - along * way[0], other[1] - along * way[1], other[2] - along * way[2]};
		const double length = std::sqrt(Dot(over, over));
		const auto at = [&](double far) {
			PlanetPlace moved;
			for (size_t axis = 0; axis < 3; ++axis)
				moved[axis] = way[axis] + over[axis] / length * far;
			const double full = std::sqrt(Dot(moved, moved));
			for (double &axis : moved)
				axis /= full;
			return map->At(moved);
		};
		const double small = 1.0e-5;
		const double before = at(-small).Height, after = at(small).Height;
		const double slope = (after - before) / (2.0 * small) / radius;
		worstSlope = std::max(worstSlope, std::abs(slope - Dot(place.Slope, over) / length));
		// A kink would bend as much however short the way is.
		const double bend = (after - 2.0 * place.Height + before) / small / radius;
		worstBend = std::max(worstBend, std::abs(bend));
	}
	// A cell is 12 km wide here and the land curves over that.
	CHECK(worst < 12.0);
	CHECK(worstSlope < 1.0e-6);
	CHECK(worstBend < 1.0e-5);

	// The fold runs round the axis on every face, whose own axes all lie otherwise.
	for (int step = 0; step < 2'000; ++step) {
		const PlanetPlace way = Way(random);
		if (std::abs(way[1]) > 0.8) continue;
		const PlanetMapPlace place = map->At(way);
		const double round = std::sqrt(way[0] * way[0] + way[2] * way[2]);
		const double alike = std::abs(Dot(place.Fold, {way[2] / round, 0.0, -way[0] / round}));
		CHECK(alike > 0.995);
		CHECK(place.Folded > 0.97);
		CHECK(place.Moisture == Approx(0.5 + 0.5 * way[1]).margin(0.02));
		if (way[2] > 0.95) CHECK(place.Sea == Approx(1.0));
		if (way[2] < 0.85) CHECK(place.Sea == 0.0);
	}
}

TEST_CASE("a lake's level is known round its shore, and the maps of a world go by name", "[planetmap]") {
	std::vector<PlanetCell> cells(CELLS, PlanetCell{.Height = 30'000});
	const uint32_t middle = SIDE * SIDE * 4 + SIDE * 20 + SIDE - 1;
	cells[middle] = {.Height = 29'000, .Water = 29'900};
	for (uint32_t way = 0; way < 8; ++way)
		cells[PlanetMap::Beside(SIDE, middle, way)].Water = 29'900;
	const auto map = PlanetMap::Make(About(), cells);
	REQUIRE(map != nullptr);
	const PlanetMapPlace lake = map->At(map->WayOf(middle));
	CHECK(lake.Lake > 0.25);
	CHECK(lake.Water == map->WaterOf(cells[middle]));
	CHECK(lake.Height < lake.Water);
	const PlanetMapPlace shore = map->At(map->WayOf(PlanetMap::Beside(SIDE, middle, 0)));
	CHECK(shore.Water == lake.Water);
	CHECK(shore.Lake < lake.Lake);
	// `LakeNear` says yes wherever a place that wavers by a cell may meet the lake, and it spares the
	// rest of the ball the question.
	size_t wet = 0, near = 0;
	for (uint32_t cell = 0; cell < CELLS; ++cell) {
		near += map->LakeNear(cell);
		if (map->At(map->WayOf(cell)).Lake <= 0.0) continue;
		++wet;
		CHECK(map->LakeNear(cell));
		for (uint32_t way = 0; way < 8; ++way)
			if (const uint32_t beside = PlanetMap::Beside(SIDE, cell, way); beside != PlanetMap::NO_CELL)
				CHECK(map->LakeNear(beside));
	}
	CHECK(wet > 9);
	CHECK(near < 400);

	ecs::Store store("maps");
	CHECK(PlanetMapOf(store, core::Name("a.planet")) == nullptr);
	SetPlanetMap(store, core::Name("a.planet"), map);
	CHECK(PlanetMapOf(store, core::Name("a.planet")) == map);
	CHECK(PlanetMapOf(store, core::Name("b.planet")) == nullptr);
	// The same land read again is not held twice, and a host's maps go beside those there are.
	PlanetMaps host;
	SetPlanetMap(host, core::Name("a.planet"), PlanetMap::Make(About(), cells));
	SetPlanetMap(host, core::Name("b.planet"), Smooth());
	SetPlanetMap(store, core::Name("c.planet"), map);
	MergePlanetMaps(store, host);
	CHECK(PlanetMapOf(store, core::Name("a.planet")) == map);
	CHECK(PlanetMapOf(store, core::Name("b.planet")) == host.Rows.back().Map);
	CHECK(PlanetMapOf(store, core::Name("c.planet")) == map);
	SetPlanetMap(store, core::Name("a.planet"), Smooth());
	CHECK(PlanetMapOf(store, core::Name("a.planet"))->Signature() != map->Signature());
	SetPlanetMap(store, core::Name("a.planet"), nullptr);
	CHECK(PlanetMapOf(store, core::Name("a.planet")) == nullptr);

	// Numbers and cells no map has.
	CHECK(PlanetMap::Make(About(), std::vector<PlanetCell>(CELLS - 1)) == nullptr);
	cells[7].Way = 9;
	CHECK(PlanetMap::Make(About(), cells) == nullptr);
	PlanetMapAbout odd = About();
	odd.Highest = std::nanf("");
	CHECK(PlanetMap::Make(odd, std::vector<PlanetCell>(CELLS)) == nullptr);
	odd = About(), odd.Side = 65;
	CHECK(PlanetMap::Make(odd, std::vector<PlanetCell>(size_t(6) * 65 * 65)) == nullptr);
}

TEST_CASE("a map's file gives it back, and no other bytes give anything", "[planetmap]") {
	const auto map = Smooth();
	const std::vector<std::byte> bytes = map->Write();
	CHECK(bytes == map->Write());
	std::string why;
	const auto again = PlanetMap::Read(bytes, &why);
	INFO(why);
	REQUIRE(again != nullptr);
	CHECK(again->About() == map->About());
	CHECK(std::ranges::equal(again->Cells(), map->Cells()));
	CHECK(again->Signature() == map->Signature());

	CHECK(PlanetMap::Read(bytes, &why, SIDE) != nullptr);
	CHECK(PlanetMap::Read(bytes, &why, SIDE - 1) == nullptr);
	CHECK(why == "it is larger than is taken here");

	// Any bit that is wrong is found by the sum.
	std::mt19937 random(9);
	for (int round = 0; round < 300; ++round) {
		std::vector<std::byte> bad = bytes;
		bad[random() % bad.size()] ^= std::byte(1 << random() % 8);
		CHECK(PlanetMap::Read(bad) == nullptr);
		CHECK(PlanetMap::Read(std::span(bytes).first(random() % bytes.size())) == nullptr);
	}
	std::vector<std::byte> longer = bytes;
	longer.push_back(std::byte{0});
	CHECK(PlanetMap::Read(longer) == nullptr);

	// Somebody who knows the sum gets no further: every byte of the head, then of the rest.
	for (size_t at = 0; at < 400; ++at)
		for (const int value : {0, 1, 127, 255}) {
			std::vector<std::byte> bad = bytes;
			if (bad[at] == std::byte(value)) continue;
			bad[at] = std::byte(value);
			// The numbers of the planet come first and may be others, and so may what was packed.
			if (const auto other = PlanetMap::Read(Resummed(std::move(bad)))) {
				CHECK((at < 47 || at >= 275));
				CHECK(other->Cells().size() == size_t(6) * other->About().Side * other->About().Side);
			}
		}
	for (int round = 0; round < 300; ++round) {
		std::vector<std::byte> bad = bytes;
		for (int count = 0; count < 4; ++count)
			bad[random() % bad.size()] = std::byte(random());
		const auto other = PlanetMap::Read(Resummed(std::move(bad)));
		if (other != nullptr) CHECK(other->Cells().size() == CELLS);
	}
}
