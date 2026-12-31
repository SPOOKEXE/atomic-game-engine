// Where the woods of a round body stand and where the land between them is open.

#include <engine/core/math/Noise.hpp>
#include <engine/scene/planets/FarWoods.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>

TEST_SUITE_ID("engine.scene.farwoods")
TEST_DEPENDS("engine.scene.planetground")

using engine::scene::GroupedAt;
using engine::scene::GroveAt;
using engine::scene::GroveShare;
using engine::scene::PlanetPlace;
using engine::scene::ThicketAt;
using engine::scene::WoodedAt;
using engine::scene::WoodShift;

namespace {
	double Part(uint64_t &draw) {
		return double(engine::core::math::noise::Mix(++draw) >> 11) / 9007199254740992.0;
	}
	// Somewhere on a ball of a thousand kilometres.
	PlanetPlace Foot(uint64_t &draw) {
		const double up = Part(draw) * 2.0 - 1.0, turn = Part(draw) * 6.283185307179586;
		const double ring = std::sqrt(1.0 - up * up) * 1.0e6;
		return {ring * std::cos(turn), up * 1.0e6, ring * std::sin(turn)};
	}
}

TEST_CASE("woods cover the part of the land that they were given, in copses with a rim") {
	const WoodShift shift = engine::scene::WoodShiftOf(7);
	for (const float part : {0.05f, 0.14f, 0.3f, 0.5f, 0.75f, 0.93f}) {
		uint64_t draw = 11;
		double under = 0.0, rim = 0.0;
		constexpr int PLACES = 200'000;
		for (int place = 0; place < PLACES; ++place) {
			const float wood = WoodedAt(part, Foot(draw), shift);
			CHECK_FALSE((wood < 0.0f || wood > 1.0f));
			under += double(wood);
			rim += wood > 0.0f && wood < 1.0f ? 1.0 : 0.0;
		}
		INFO("asked for " << part << ", under woods " << under / PLACES << ", rims " << rim / PLACES);
		CHECK(std::abs(under / PLACES - double(part)) < 0.02);
		CHECK(rim / PLACES < 0.45);
	}
	uint64_t draw = 5;
	for (int place = 0; place < 1000; ++place) {
		const PlanetPlace foot = Foot(draw);
		CHECK(WoodedAt(1.0f, foot, shift) == 1.0f);
		CHECK(WoodedAt(0.0f, foot, shift) == 0.0f);
	}
}

TEST_CASE("the rim of a forest has shapes some kilometres wide, and copses are some dozen metres wide") {
	const WoodShift shift = engine::scene::WoodShiftOf(3);
	// Squares of 1 km in a land that is half wood: were they alike, space would show an even grey.
	double sum = 0.0, squares = 0.0;
	constexpr int SQUARES = 400, POINTS = 400;
	uint64_t draw = 21;
	for (int square = 0; square < SQUARES; ++square) {
		const PlanetPlace corner = Foot(draw);
		double here = 0.0;
		for (int point = 0; point < POINTS; ++point)
			here += double(WoodedAt(
				0.5f,
				{corner[0] + Part(draw) * 1000.0,
				 corner[1] + Part(draw) * 1000.0,
				 corner[2] + Part(draw) * 1000.0},
				shift
			));
		here /= POINTS;
		sum += here;
		squares += here * here;
	}
	const double mean = sum / SQUARES, spread = std::sqrt(squares / SQUARES - mean * mean);
	INFO("mean " << mean << ", spread " << spread);
	CHECK(spread > 0.15);

	// Along a line: how often wood begins.
	int begins = 0;
	bool before = false;
	for (int step = 0; step < 100'000; ++step) {
		const bool wood = WoodedAt(0.5f, {double(step) * 2.0, 1.0e6, 0.0}, shift) > 0.5f;
		begins += wood && !before ? 1 : 0;
		before = wood;
	}
	INFO("a copse each " << 200'000.0 / begins << " m");
	CHECK(200'000.0 / begins > 60.0);
	CHECK(200'000.0 / begins < 300.0);
}

TEST_CASE("trees with room around them stand in groups, as many in all as were asked for") {
	const WoodShift shift = engine::scene::WoodShiftOf(9);
	uint64_t draw = 31;
	double sum = 0.0, bare = 0.0, thick = 0.0;
	constexpr int PLACES = 200'000;
	for (int place = 0; place < PLACES; ++place) {
		const PlanetPlace foot = Foot(draw);
		const float grouped = GroupedAt(0.2f, foot, shift);
		sum += double(grouped);
		bare += grouped < 0.3f ? 1.0 : 0.0;
		thick += grouped > 1.7f ? 1.0 : 0.0;
		// A closed wood has no gaps to group them by.
		CHECK(GroupedAt(0.6f, foot, shift) == 1.0f);
	}
	INFO("on average " << sum / PLACES << ", bare " << bare / PLACES << ", thick " << thick / PLACES);
	CHECK(std::abs(sum / PLACES - 1.0) < 0.02);
	CHECK(bare / PLACES > 0.15);
	CHECK(thick / PLACES > 0.15);
}

TEST_CASE("shrubs stand in thickets with bare land between them") {
	const WoodShift shift = engine::scene::WoodShiftOf(9);
	uint64_t draw = 77;
	double sum = 0.0, bare = 0.0, full = 0.0, changes = 0.0;
	constexpr int PLACES = 200'000;
	for (int place = 0; place < PLACES; ++place) {
		PlanetPlace foot = Foot(draw);
		const double here = ThicketAt(foot, shift);
		foot[0] += 1.0;
		sum += here;
		bare += here < 0.05 ? 1.0 : 0.0;
		full += here > 0.95 ? 1.0 : 0.0;
		changes += (here < 0.5) != (ThicketAt(foot, shift) < 0.5) ? 1.0 : 0.0;
	}
	INFO(
		"on average " << sum / PLACES << ", bare " << bare / PLACES << ", full " << full / PLACES
					  << ", a rim each " << PLACES / changes << " m"
	);
	CHECK(std::abs(sum / PLACES - double(engine::scene::THICKETS)) < 0.02);
	CHECK(bare / PLACES > 0.2);
	CHECK(full / PLACES > 0.2);
	CHECK(PLACES / changes > 10.0);
	CHECK(PLACES / changes < 60.0);
}

TEST_CASE("each kind of tree has groves of its own and as much land as it was given") {
	const WoodShift shift = engine::scene::WoodShiftOf(17);
	// Four kinds, of which some are rare.
	const std::array<float, 5> row{0.0f, 0.06f, 0.3f, 0.85f, 1.0f};
	std::array<double, 4> kinds{};
	std::array<double, 10> tenths{};
	uint64_t draw = 5;
	constexpr int PLACES = 200'000;
	for (int place = 0; place < PLACES; ++place) {
		const float grove = GroveAt(Foot(draw), shift);
		++tenths[std::min(size_t(grove * 10.0f), size_t(9))];
		float all = 0.0f;
		for (size_t kind = 0; kind < kinds.size(); ++kind) {
			const float share = GroveShare(grove, row[kind], row[kind + 1]);
			all += share;
			kinds[kind] += double(share);
		}
		CHECK_FALSE(std::abs(all - 1.0f) > 1e-4f);
	}
	for (const double tenth : tenths) {
		INFO(tenth / PLACES << " of the land in a tenth");
		CHECK(std::abs(tenth / PLACES - 0.1) < 0.015);
	}
	for (size_t kind = 0; kind < kinds.size(); ++kind) {
		const double given = double(row[kind + 1]) - double(row[kind]);
		INFO("kind " << kind << " has " << kinds[kind] / PLACES << " of the land, given " << given);
		CHECK(std::abs(kinds[kind] / PLACES - given) < 0.02);
	}
	// Along a line: how far it is from one grove to the next.
	PlanetPlace foot = Foot(draw);
	double changes = 0.0;
	for (int place = 0; place < PLACES; ++place) {
		const float here = GroveAt(foot, shift);
		foot[0] += 1.0;
		changes += (here < 0.5f) != (GroveAt(foot, shift) < 0.5f) ? 1.0 : 0.0;
	}
	INFO("a new grove each " << PLACES / changes << " m");
	CHECK(PLACES / changes > 100.0);
	CHECK(PLACES / changes < 300.0);
}

// Trees are planted by it on every machine, so its bits are kept.
TEST_CASE("woods stand at the same places on every machine") {
	uint64_t draw = 1, hash = 1, groves = 1;
	const WoodShift shift = engine::scene::WoodShiftOf(20261230);
	for (int place = 0; place < 20'000; ++place) {
		const PlanetPlace foot = Foot(draw);
		hash = engine::core::math::noise::Mix(
			hash ^ std::bit_cast<uint32_t>(WoodedAt(float(Part(draw)), foot, shift))
		);
		hash = engine::core::math::noise::Mix(hash ^ std::bit_cast<uint32_t>(GroupedAt(0.2f, foot, shift)));
		hash = engine::core::math::noise::Mix(hash ^ std::bit_cast<uint32_t>(ThicketAt(foot, shift)));
		groves = engine::core::math::noise::Mix(groves ^ std::bit_cast<uint32_t>(GroveAt(foot, shift)));
	}
	CHECK(hash == 0xcaa671c0c10ec85dull);
	CHECK(groves == 0x8ed473136252850bull);
}
