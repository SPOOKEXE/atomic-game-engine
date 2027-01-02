#include <engine/ecs/Store.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/WallClock.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>

TEST_SUITE_ID("engine.world.wallclock")
using namespace engine;

TEST_CASE("a replica draws the server's clock to its messages and never sets it back", "[world][wallclock]") {
	world::RegisterWallClockTypes();
	ecs::Store store("replica");
	constexpr float STEP = 1.0f / 60.0f;
	constexpr double UNIX = 1'800'000'000.0;
	constexpr uint64_t BEGINS = 5000;
	const auto shown = [&] {
		return store.Resource<world::AuthorityTick>()->UnixOffset + store.Time().Elapsed;
	};
	const auto due = [&](double ticks) { return UNIX + ticks / 60.0; };

	// Nothing to draw to before the server has told its clock.
	world::HearAuthorityTick(store, BEGINS);
	CHECK(store.Resource<world::AuthorityTick>()->UnixOffset == 0.0);
	store.SetResource(world::ServerClock{UNIX, 1.0 / 60.0});
	world::HearAuthorityTick(store, BEGINS);
	CHECK(std::fabs(shown() - due(BEGINS)) < 1.0e-5);

	// Each word is up to three ticks old, some come two in one tick, and none come for two
	// seconds in the middle, after which the next is a quarter of a second behind.
	double last = shown();
	double least = 1.0, most = 0.0;
	uint64_t late = 0;
	for (uint64_t tick = 1; tick <= 1800; ++tick) {
		store.AdvanceTick(STEP);
		if (tick == 1020) late = 15;
		if (tick < 900 || tick >= 1020) world::HearAuthorityTick(store, BEGINS + tick - late - tick * 7 % 4);
		if (tick % 5 == 0 && (tick < 900 || tick >= 1020))
			world::HearAuthorityTick(store, BEGINS + tick - late);
		const double now = shown();
		least = std::fmin(least, now - last);
		most = std::fmax(most, now - last);
		last = now;
	}
	CHECK(least > 0.6 * STEP);
	CHECK(most < 1.15 * STEP);
	// It has come to where the words are, a tick or two behind the newest of them.
	CHECK(std::fabs(last - due(double(BEGINS + 1800 - 15) - 1.5)) < 1.5 * STEP);

	// A stall in which the server left out a second more than the replica did, either way
	// round: the replica runs slower or faster for a while, and never leaps or goes back.
	for (const uint64_t lost : {75, 0}) {
		INFO("the server is " << lost << " ticks behind");
		least = 1.0;
		most = 0.0;
		for (uint64_t tick = 1801; tick <= 2700; ++tick) {
			store.AdvanceTick(STEP);
			world::HearAuthorityTick(store, BEGINS + tick - lost + (lost == 0 ? 900 : 0));
			const double now = shown();
			least = std::fmin(least, now - last);
			most = std::fmax(most, now - last);
			last = now;
		}
		CHECK(least > 0.75 * STEP);
		CHECK(most < 1.25 * STEP);
		CHECK(std::fabs(last - due(double(BEGINS + 2700 - lost + (lost == 0 ? 900 : 0)))) < STEP);
	}

	// A server that is somewhere else altogether is believed at once.
	world::HearAuthorityTick(store, BEGINS * 3);
	CHECK(std::fabs(shown() - due(double(BEGINS * 3))) < 1.0e-5);
}

TEST_CASE("a world that takes long to arrive does not set its clock back", "[world][wallclock]") {
	world::RegisterWallClockTypes();
	ecs::Store store("replica");
	constexpr float STEP = 1.0f / 60.0f;
	constexpr double UNIX = 1'800'000'000.0;
	constexpr uint64_t TAKEN = 5000;

	// Ninety ticks of pieces, one of them after newer word, and the clock with the last.
	for (uint64_t tick = 0; tick < 90; ++tick) {
		world::HearAuthorityTick(store, TAKEN);
		if (tick == 40) world::HearAuthorityTick(store, TAKEN + 40);
		CHECK(store.Resource<world::AuthorityTick>()->UnixOffset == 0.0);
		store.AdvanceTick(STEP);
	}
	store.SetResource(world::ServerClock{UNIX, 1.0 / 60.0});
	world::HearAuthorityTick(store, TAKEN);
	const double shown = store.Resource<world::AuthorityTick>()->UnixOffset + store.Time().Elapsed;
	CHECK(std::fabs(shown - (UNIX + (TAKEN + 90) / 60.0)) < 1.0e-3);
}
