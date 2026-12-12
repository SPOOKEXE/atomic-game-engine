#include <engine/core/FixedTimestep.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <limits>

TEST_SUITE_ID("engine.core.fixedtimestep")

using Catch::Approx;
using engine::core::FixedTimestep;

TEST_CASE("the delta is the rate inverted, never varies, and a non-positive rate is refused", "[timestep]") {
	{
		FixedTimestep timestep(60.0);

		REQUIRE(timestep.Rate() == Approx(60.0));
		REQUIRE(timestep.Delta() == Approx(1.0f / 60.0f));

		// Whatever the frame did, the tick delta is the same. That is the whole
		// point - a system integrating by it produces the same result at any
		// frame rate.
		timestep.Advance(0.100f);
		REQUIRE(timestep.Delta() == Approx(1.0f / 60.0f));
	}

	{
		// Would divide to infinity, then run the clamp every frame forever.
		REQUIRE(FixedTimestep(0.0).Rate() > 0.0);
		REQUIRE(FixedTimestep(-30.0).Rate() > 0.0);
	}
}

TEST_CASE("Advance runs whole ticks, carries the remainder and ignores non-positive frames", "[timestep]") {
	{
		FixedTimestep timestep(60.0);

		// 300 fps against a 60 Hz tick. Four frames in five advance nothing, and
		// that is correct rather than a stall.
		REQUIRE(timestep.Advance(1.0f / 300.0f) == 0);
		REQUIRE(timestep.TotalTicks() == 0);
	}

	{
		FixedTimestep timestep(60.0);
		const float frame = 1.0f / 300.0f;

		int total = 0;
		for (int index = 0; index < 5; index++) {
			total += timestep.Advance(frame);
		}

		// Five frames of 1/300 is 1/60 exactly.
		REQUIRE(total == 1);
		REQUIRE(timestep.TotalTicks() == 1);
	}

	{
		FixedTimestep timestep(60.0);

		// 20 fps against a 60 Hz tick.
		REQUIRE(timestep.Advance(1.0f / 20.0f) == 3);
		REQUIRE(timestep.TotalTicks() == 3);
	}

	{
		FixedTimestep timestep(60.0);

		REQUIRE(timestep.Advance(0.0f) == 0);
		REQUIRE(timestep.Advance(-1.0f) == 0);
		REQUIRE(timestep.TotalTicks() == 0);
	}
}

TEST_CASE("the tick rate holds across render rates", "[timestep]") {
	// RENDER_PIPELINE.md §14's measurement, as a test rather than a note:
	// ticks per second must hold at 60 whatever the frame rate is.
	for (const double fps : {30.0, 60.0, 144.0, 300.0, 600.0}) {
		FixedTimestep timestep(60.0);
		const auto frame = static_cast<float>(1.0 / fps);

		// One simulated second.
		for (int index = 0; index < static_cast<int>(fps); index++) {
			timestep.Advance(frame);
		}

		REQUIRE(timestep.TotalTicks() >= 59);
		REQUIRE(timestep.TotalTicks() <= 60);
		REQUIRE(timestep.Dropped() == 0);
	}
}

TEST_CASE("a long stall is dropped, not carried", "[timestep]") {
	FixedTimestep timestep(60.0);

	// Two seconds of stall is 120 ticks owed. Running them would take longer
	// than a frame, arriving at the next frame owing even more - the death
	// spiral. Giving up is visible and recoverable; the spiral is neither.
	const int ticks = timestep.Advance(2.0f);
	REQUIRE(ticks == FixedTimestep::MAXIMUM_TICKS_PER_FRAME);
	REQUIRE(timestep.Dropped() > 100);

	// And the frame after a stall is back to normal, which is the property
	// carrying the remainder would destroy.
	REQUIRE(timestep.Advance(1.0f / 60.0f) == 1);
}

TEST_CASE("a host can choose a narrower catch-up ceiling", "[timestep]") {
	FixedTimestep timestep(60.0);

	REQUIRE(timestep.Advance(1.0f, 2) == 2);
	CHECK(timestep.TotalTicks() == 2);
	CHECK(timestep.Dropped() > 50);

	// The discarded time is not carried into another expensive driver frame.
	CHECK(timestep.Advance(1.0f / 60.0f, 2) == 1);
}

TEST_CASE("alpha is where the render sits between ticks and stays in range", "[timestep]") {
	{
		FixedTimestep timestep(60.0);

		timestep.Advance(1.0f / 60.0f);
		REQUIRE(timestep.Alpha() == Approx(0.0f).margin(1e-3));

		// Half a tick further on.
		timestep.Advance(1.0f / 120.0f);
		REQUIRE(timestep.Alpha() == Approx(0.5f).margin(1e-3));
	}

	{
		FixedTimestep timestep(60.0);

		for (const float frame : {0.0f, 0.001f, 0.016f, 0.5f, 2.0f}) {
			timestep.Advance(frame);
			REQUIRE(timestep.Alpha() >= 0.0f);
			REQUIRE(timestep.Alpha() <= 1.0f);
		}
	}
}

TEST_CASE("SecondsUntilTick is the frame time left before Advance owes a tick", "[timestep]") {
	FixedTimestep timestep(50.0);
	CHECK(timestep.SecondsUntilTick() == Approx(0.02));

	CHECK(timestep.Advance(0.015f) == 0);
	CHECK(timestep.SecondsUntilTick() == Approx(0.005).margin(1e-6));

	// Feeding the reported wait, past float rounding, makes the tick owed.
	CHECK(timestep.Advance(static_cast<float>(timestep.SecondsUntilTick() + 1e-6)) == 1);
	CHECK(timestep.SecondsUntilTick() == Approx(0.02).margin(1e-5));

	// A rate change moves the deadline at once, and an owed tick waits for nothing.
	timestep.SetRate(200.0);
	CHECK(timestep.SecondsUntilTick() == Approx(0.005).margin(1e-5));
	timestep.SetRate(50.0);
	CHECK(timestep.Advance(0.019f) == 0);
	timestep.SetRate(100.0);
	CHECK(timestep.SecondsUntilTick() == 0.0);
	CHECK(timestep.Advance(0.0f) == 1);
}

TEST_CASE("changing the rate keeps the accumulated time", "[timestep]") {
	FixedTimestep timestep(60.0);
	timestep.Advance(1.0f / 120.0f);

	// Half a 60 Hz tick is a whole 120 Hz one. Discarding the accumulator on a
	// rate change would silently lose it.
	timestep.SetRate(120.0);
	REQUIRE(timestep.Advance(0.0f) == 1);
}

TEST_CASE("Reset clears everything", "[timestep]") {
	FixedTimestep timestep(60.0);
	timestep.Advance(2.0f);

	timestep.Reset();
	REQUIRE(timestep.TotalTicks() == 0);
	REQUIRE(timestep.Dropped() == 0);
	REQUIRE(timestep.Alpha() == Approx(0.0f));
}

TEST_CASE("a captured timestep resumes its remainder and counters", "[timestep]") {
	FixedTimestep source(10.0);
	REQUIRE(source.Advance(0.35f, 1) == 1);
	REQUIRE(source.Dropped() == 2);
	REQUIRE(source.Advance(0.06f) == 0);
	FixedTimestep restored;
	REQUIRE(restored.Restore(source.Capture()));
	CHECK(restored.Rate() == source.Rate());
	CHECK(restored.TotalTicks() == source.TotalTicks());
	CHECK(restored.Dropped() == source.Dropped());
	CHECK(restored.Alpha() == source.Alpha());
	CHECK(restored.Advance(0.05f) == source.Advance(0.05f));
	CHECK(restored.TotalTicks() == source.TotalTicks());
}

TEST_CASE("invalid timestep state is refused without changing the clock", "[timestep]") {
	FixedTimestep clock(10.0);
	clock.Advance(0.06f);
	const auto before = clock.Capture();
	auto invalid = before;
	invalid.Rate = std::numeric_limits<double>::quiet_NaN();
	CHECK_FALSE(clock.Restore(invalid));
	invalid = before;
	invalid.Accumulator = std::numeric_limits<double>::infinity();
	CHECK_FALSE(clock.Restore(invalid));
	invalid.Accumulator = -1.0;
	CHECK_FALSE(clock.Restore(invalid));
	invalid = before;
	invalid.Rate = std::numeric_limits<double>::denorm_min();
	CHECK_FALSE(clock.Restore(invalid));
	CHECK(clock.Capture().Rate == before.Rate);
	CHECK(clock.Capture().Accumulator == before.Accumulator);
	CHECK(clock.Capture().Ticks == before.Ticks);
	CHECK(clock.Capture().DroppedTicks == before.DroppedTicks);
}

TEST_CASE("large timestep states clamp without overflowing counters", "[timestep]") {
	FixedTimestep clock;
	auto state = clock.Capture();
	state.Rate = 1.0;
	state.Accumulator = static_cast<double>(std::numeric_limits<int>::max());
	state.Ticks = std::numeric_limits<uint64_t>::max() - 1;
	REQUIRE(clock.Restore(state));
	CHECK(clock.Advance(1.0f) == FixedTimestep::MAXIMUM_TICKS_PER_FRAME);
	CHECK(clock.TotalTicks() == std::numeric_limits<uint64_t>::max());
	CHECK(
		clock.Dropped() ==
		static_cast<uint64_t>(std::numeric_limits<int>::max()) + 1 - FixedTimestep::MAXIMUM_TICKS_PER_FRAME
	);
	state.Accumulator = std::numeric_limits<double>::max();
	state.DroppedTicks = 10;
	REQUIRE(clock.Restore(state));
	CHECK(clock.Advance(0.0f) == FixedTimestep::MAXIMUM_TICKS_PER_FRAME);
	CHECK(clock.Dropped() == std::numeric_limits<uint64_t>::max());
}

TEST_CASE("a rate meter reports counts per second once per window", "[timestep][rate]") {
	engine::core::RateMeter meter;
	CHECK_FALSE(meter.Sample(0.0, 100));
	CHECK_FALSE(meter.Sample(0.5, 130));
	CHECK_FALSE(meter.Valid);
	CHECK(meter.Sample(1.0, 160));
	CHECK(meter.Valid);
	CHECK(meter.Rate == Approx(60.0f));

	// Another counter restarts the window rather than borrowing this one's base.
	CHECK_FALSE(meter.Sample(1.5, 5, 7));
	CHECK_FALSE(meter.Valid);
	CHECK(meter.Rate == 0.0f);
	CHECK(meter.Sample(2.5, 35, 7));
	CHECK(meter.Rate == Approx(30.0f));
}
