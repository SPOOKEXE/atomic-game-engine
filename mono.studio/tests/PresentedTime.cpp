#include "PresentedTime.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>

TEST_SUITE_ID("studio.presented-time")

TEST_CASE(
	"panels drawn in turn move each of their worlds on by all the time that passed", "[studio][viewport]"
) {
	using engine::world::WorldId;
	studio::PresentedTime time;
	const auto is = [](float a, float b) { return std::fabs(a - b) < 1.0e-5f; };
	constexpr float STEP = 0.01f;
	const WorldId server(3), client(7);
	float served = 0.0f, shown = 0.0f;
	for (int frame = 0; frame < 100; ++frame) {
		time.Begin(STEP);
		// The server's world is behind both panels, the client's in one of them.
		served += time.Take(server);
		if (frame % 2 == 0) shown += time.Take(client);
	}
	CHECK(is(served, 100 * STEP));
	CHECK(is(shown, 99 * STEP));

	// A second panel of the same frame finds the world moved on already.
	CHECK(time.Take(server) == 0.0f);

	// One that was out of sight for long is not rushed through all of it, but a frame that
	// took long itself is given whole.
	for (int frame = 0; frame < 1000; ++frame)
		time.Begin(STEP);
	CHECK(is(time.Take(client), studio::PRESENTED_MOST_SECONDS));
	time.Begin(0.75f);
	CHECK(is(time.Take(client), 0.75f));
}
