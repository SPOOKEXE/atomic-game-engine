#include "diagnostics/VulkanTimestamps.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <vector>

TEST_SUITE_ID("engine.render.timingsamples")

using engine::render::TimingTurns;

// Studio draws one viewport a frame, in turn. With one frame in four timed at a
// fixed place, one of two viewports was never timed at all.
TEST_CASE("every view drawn in turn has its GPU time taken", "[render][diagnostics]") {
	constexpr uint32_t RATE = 4;
	for (size_t views = 1; views <= 33; views++) {
		INFO(views);
		TimingTurns turns;
		std::vector<size_t> timed(views);
		constexpr size_t ROUNDS = 40;
		for (size_t frame = 0; frame < ROUNDS * views; frame++) {
			const size_t view = frame % views;
			if (turns.Due(view, RATE)) {
				turns.Taken(view);
				timed[view]++;
			}
		}
		// One in four of each view's frames, so also of all frames.
		for (const size_t count : timed)
			CHECK(count == ROUNDS / RATE);
	}
}

TEST_CASE("a view without a free query pool stays due", "[render][diagnostics]") {
	TimingTurns turns;
	CHECK(turns.Due(3, 4));
	CHECK(turns.Due(3, 4));
	turns.Taken(3);
	CHECK_FALSE(turns.Due(3, 4));
	CHECK_FALSE(turns.Due(3, 4));
	CHECK_FALSE(turns.Due(3, 4));
	CHECK(turns.Due(3, 4));

	// Off times nothing, and a rate of one times every frame.
	CHECK_FALSE(turns.Due(3, 0));
	turns.Taken(3);
	CHECK(turns.Due(3, 1));
}

TEST_CASE("more views than are counted start again", "[render][diagnostics]") {
	TimingTurns turns;
	for (size_t view = 0; view < TimingTurns::MAXIMUM_VIEWS; view++) {
		CHECK(turns.Due(view, 4));
		turns.Taken(view);
	}
	CHECK_FALSE(turns.Due(0, 4));
	CHECK(turns.Due(TimingTurns::MAXIMUM_VIEWS, 4));
	CHECK(turns.Due(0, 4));
}
