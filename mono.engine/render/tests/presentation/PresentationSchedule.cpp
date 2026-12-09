// Presentation deadline arithmetic, including the wait exposed to the host.

#include <engine/render/presentation/PresentationSchedule.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <limits>

TEST_SUITE_ID("engine.render.presentation-schedule")

using engine::render::PresentationSchedule;

namespace {
	using namespace std::chrono_literals;

	PresentationSchedule::TimePoint At(std::chrono::nanoseconds offset) {
		return PresentationSchedule::TimePoint{} + offset;
	}
}

TEST_CASE("an unlimited or unstarted schedule is always due and never waits", "[render][presentation]") {
	PresentationSchedule unlimited;
	CHECK(unlimited.Remaining(At(1s)) == 0ns);
	CHECK(unlimited.Due(At(0ns)));
	unlimited.Consume(At(0ns));
	CHECK(unlimited.Due(At(1ns)));
	CHECK(unlimited.Remaining(At(1ns)) == 0ns);

	PresentationSchedule unstarted;
	unstarted.SetRate(60);
	CHECK(unstarted.Remaining(At(1s)) == 0ns);
}

TEST_CASE(
	"a limited schedule presents immediately, on its boundary and after a rate change",
	"[render][presentation]"
) {
	PresentationSchedule schedule;
	schedule.SetRate(100);
	REQUIRE(schedule.Due(At(1s)));
	// Observing a due frame does not consume it.
	CHECK(schedule.Due(At(1s)));
	schedule.Consume(At(1s));
	CHECK(schedule.Remaining(At(1004ms)) == 6ms);
	CHECK_FALSE(schedule.Due(At(1009ms)));
	CHECK(schedule.Due(At(1010ms)));
	CHECK(schedule.Remaining(At(1010ms)) == 0ns);

	// Late presentation drops missed slots rather than bursting.
	PresentationSchedule late;
	late.SetRate(10);
	REQUIRE(late.Due(At(0ns)));
	late.Consume(At(450ms));
	CHECK_FALSE(late.Due(At(499ms)));
	CHECK(late.Due(At(500ms)));

	// Setting a rate, even the same one, restarts with an immediate opportunity.
	PresentationSchedule changed;
	changed.SetRate(30);
	REQUIRE(changed.Due(At(0ns)));
	changed.Consume(At(0ns));
	REQUIRE_FALSE(changed.Due(At(1ms)));
	changed.SetRate(120);
	CHECK(changed.Due(At(1ms)));
	changed.Consume(At(1ms));
	REQUIRE_FALSE(changed.Due(At(2ms)));
	changed.SetRate(120);
	CHECK(changed.Due(At(2ms)));

	// A rate above the clock resolution still advances by one tick.
	PresentationSchedule fastest;
	fastest.SetRate(std::numeric_limits<uint32_t>::max());
	REQUIRE(fastest.Due(At(0ns)));
	fastest.Consume(At(0ns));
	CHECK_FALSE(fastest.Due(At(0ns)));
	CHECK(fastest.Due(At(1ns)));
}
