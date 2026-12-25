#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <client/GraphRefusals.hpp>

TEST_SUITE_ID("client.graphrefusals")

TEST_CASE("a graph says once why it does not publish, and waits for a picture", "[client][imagegraph]") {
	using client::GraphRefusals;
	GraphRefusals refusals;
	const auto said = [&](const char *reason, uint32_t patience, uint32_t tries) {
		uint32_t times = 0;
		for (uint32_t index = 0; index < tries; ++index)
			times += refusals.Due(reason, patience);
		return times;
	};
	CHECK(said("a loop", 0, 1) == 1);
	CHECK(said("a loop", 0, 500) == 0);

	// A picture that comes in time is not worth a word. One that stays away is, once, and two
	// outputs that wait for different pictures do not keep each other quiet.
	CHECK(said("late", GraphRefusals::PATIENCE, GraphRefusals::PATIENCE) == 0);
	uint32_t first = 0, second = 0;
	for (uint32_t pass = 0; pass < 3 * GraphRefusals::PATIENCE; ++pass) {
		first += refusals.Due("source1", GraphRefusals::PATIENCE);
		second += refusals.Due("source2", GraphRefusals::PATIENCE);
	}
	CHECK(first == 1);
	CHECK(second == 1);
}
