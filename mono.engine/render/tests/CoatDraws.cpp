// Which coated parts share a draw, and in what order. See `scatter/CoatDraws.hpp`.

#include "scatter/CoatDraws.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <vector>

TEST_SUITE_ID("engine.render.coatdraws")

using engine::render::CoatDraws;
using engine::render::CoatSeen;

namespace {
	CoatSeen CoatAt(float distance, float layers, const void *pieces = nullptr) {
		return {.Layers = layers, .Pixels = 100.0f / distance, .Distance = distance, .Pieces = pieces};
	}

	std::vector<uint32_t> SlotsOf(const CoatDraws &coats, const CoatDraws::Draw &draw) {
		const auto slots = coats.Slots().subspan(draw.First, draw.Count);
		return {slots.begin(), slots.end()};
	}
}

TEST_CASE("coated parts share draws wherever they stand, nearest first", "[render][scatter]") {
	const int grass = 0, moss = 0;
	CoatDraws coats;
	CHECK(coats.Empty());

	// Two looks by turns, as a mixed scene has them.
	coats.Add(0, 10, CoatAt(30.0f, 4.0f, &grass));
	coats.Add(1, 11, CoatAt(5.0f, 6.0f, &moss));
	coats.Add(0, 12, CoatAt(20.0f, 5.0f, &grass));
	coats.Add(1, 13, CoatAt(4.0f, 7.0f, &moss));
	// The same look and pieces, but near enough for many more layers.
	coats.Add(0, 14, CoatAt(1.0f, 20.0f, &grass));
	// Skins only: nothing to gain from an order of their own.
	coats.Add(0, 15, CoatAt(90.0f, 0.0f));
	coats.Add(0, 16, CoatAt(80.0f, 0.0f));

	const auto draws = coats.Sort();
	REQUIRE(draws.size() == 4);
	CHECK(std::ranges::is_sorted(draws, {}, [](const CoatDraws::Draw &draw) { return draw.Seen.Distance; }));

	CHECK(SlotsOf(coats, draws[0]) == std::vector<uint32_t>{14});
	CHECK(SlotsOf(coats, draws[1]) == std::vector<uint32_t>{13, 11});
	CHECK(SlotsOf(coats, draws[2]) == std::vector<uint32_t>{12, 10});
	CHECK(SlotsOf(coats, draws[3]) == std::vector<uint32_t>{15, 16});
	CHECK(draws[1].Look == 1);
	CHECK(draws[2].Look == 0);

	// A draw has what the part that needs the most asks for.
	CHECK(draws[2].Seen.Layers == 5.0f);
	CHECK(draws[2].Seen.Pixels == 5.0f);
	CHECK(draws[2].Seen.Distance == 20.0f);
	CHECK(draws[2].Seen.Pieces == &grass);

	// Every slot is in one draw, and the draws follow each other without a gap.
	uint32_t next = 0;
	for (const CoatDraws::Draw &draw : draws) {
		CHECK(draw.First == next);
		next += draw.Count;
	}
	CHECK(next == 7);

	// The next pass starts from nothing, with the first key as good as new.
	coats.Clear();
	CHECK(coats.Empty());
	coats.Add(0, 3, CoatAt(80.0f, 0.0f));
	REQUIRE(coats.Sort().size() == 1);
	CHECK(coats.Slots().front() == 3);
}
