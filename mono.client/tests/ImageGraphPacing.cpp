#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <client/ImageGraphPacing.hpp>

TEST_SUITE_ID("client.imagegraphpacing")

TEST_CASE("image graphs are looked through once a drawn frame, and on the clock without one", "[client]") {
	using namespace std::chrono_literals;
	const client::ImageGraphPacing::Clock::time_point start{1h};
	client::ImageGraphPacing pacing;

	CHECK(pacing.Due(0, start));
	CHECK_FALSE(pacing.Due(0, start));
	CHECK_FALSE(pacing.Due(0, start + 7ms));

	// A drawn frame asks at once, however short it was.
	CHECK(pacing.Due(1, start + 7ms));
	CHECK_FALSE(pacing.Due(1, start + 14ms));

	// Nothing drawn: the wait counts from the last look, not from the last frame.
	CHECK(pacing.Due(1, start + 15ms));
	CHECK_FALSE(pacing.Due(1, start + 22ms));
	CHECK(pacing.Due(1, start + 23ms));
}
