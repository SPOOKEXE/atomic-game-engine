// Presentation deadline arithmetic, including the wait exposed to the host.

#include <engine/render/presentation/PresentationSchedule.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <vector>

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

	// Late presentation is followed at once and drops what it missed rather than bursting.
	PresentationSchedule late;
	late.SetRate(10);
	REQUIRE(late.Due(At(0ns)));
	late.Consume(At(450ms));
	CHECK(late.Due(At(450ms)));
	late.Consume(At(451ms));
	CHECK_FALSE(late.Due(At(549ms)));
	CHECK(late.Due(At(550ms)));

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

// Runs a loop as the client does on made-up time: wait until a frame is due, draw it, consume. Every wait
// runs `overslept` too long, as a real one does. Returns when each frame started.
static std::vector<std::chrono::nanoseconds> FramesOf(
	uint32_t rate, const std::vector<std::chrono::nanoseconds> &costs, std::chrono::nanoseconds overslept
) {
	PresentationSchedule schedule;
	schedule.SetRate(rate);
	std::vector<std::chrono::nanoseconds> started;
	std::chrono::nanoseconds now = 1s;
	for (const auto cost : costs) {
		while (!schedule.Due(At(now)))
			now += schedule.Remaining(At(now)) + overslept;
		started.push_back(now);
		now += cost;
		schedule.Consume(At(now));
	}
	return started;
}

TEST_CASE(
	"a frame a little too long lowers the rate a little, and the cap is never passed",
	"[render][presentation]"
) {
	const auto rate = [](const std::vector<std::chrono::nanoseconds> &started) {
		return double(started.size() - 1) /
			   std::chrono::duration<double>(started.back() - started.front()).count();
	};
	for (const std::chrono::nanoseconds overslept : {0us, 60us}) {
		CAPTURE(overslept.count());
		const auto frames = [&](std::chrono::nanoseconds cost) {
			return FramesOf(240, std::vector<std::chrono::nanoseconds>(2400, cost), overslept);
		};
		// Each frame needs longer than the 4.17 ms it has.
		const double slow = rate(frames(4300us));
		INFO("4.3 ms a frame gives " << slow);
		CHECK(slow > 230.0);
		CHECK(slow < 234.0);
		for (const auto cost : {4000us, 1000us}) {
			const double held = rate(frames(cost));
			INFO(cost.count() << " us a frame give " << held);
			CHECK(held > 239.5);
			CHECK(held < 240.1);
		}

		// One frame of 30 ms among short ones. It is followed at once, and from there on the
		// frames keep their distance: what was missed stays missed.
		std::vector<std::chrono::nanoseconds> costs(200, 1ms);
		costs[100] = 30ms;
		const auto started = FramesOf(240, costs, overslept);
		CHECK(started[101] - started[100] == 30ms);
		for (size_t frame = 102; frame < started.size(); ++frame)
			CHECK(started[frame] - started[101] >= (frame - 101) * 4166us);
	}
}
