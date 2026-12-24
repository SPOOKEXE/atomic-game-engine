#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Occupancy.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <string>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.parallel.occupancy")
TEST_DEPENDS("engine.parallel.jobs")

using engine::parallel::DispatchOccupancy;
using engine::parallel::Jobs;

namespace {
	// Runs two ranges, where the worker's one starts first and outlasts the
	// caller's, sleeping or working.
	void OutlastTheCaller(bool sleeps) {
		std::atomic<bool> started{false};
		const std::thread::id caller = std::this_thread::get_id();
		Jobs::For(
			2,
			1,
			[&](size_t, size_t) {
				if (std::this_thread::get_id() == caller) {
					while (!started.load())
						std::this_thread::yield();
					return;
				}
				started.store(true);
				const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(20);
				if (sleeps) std::this_thread::sleep_until(until);
				while (std::chrono::steady_clock::now() < until) {}
			},
			1
		);
	}
}

TEST_CASE("occupancy tells a worker without a processor from one with too much work", "[jobs]") {
	Jobs::Start(2);
	// Off, nothing is counted.
	engine::parallel::ResetOccupancy();
	OutlastTheCaller(false);
	REQUIRE(engine::parallel::Occupancies().empty());

	engine::parallel::SetOccupancyTracking(true);
	// A caller that a busy machine wakes late joins late, and sees less of the sleep.
	// One that joined in time is what this is about.
	std::vector<DispatchOccupancy> rows;
	for (int attempt = 0; attempt < 20; attempt++) {
		engine::parallel::ResetOccupancy();
		OutlastTheCaller(true);
		rows = engine::parallel::Occupancies();
		REQUIRE(rows.size() == 1);
		if (rows[0].JoinNanoseconds >= 18'000'000) break;
	}
	// Named for the function that dispatched, without its arguments.
	CHECK(rows[0].Site.starts_with("OutlastTheCaller"));
	CHECK(rows[0].Pooled == 1);
	CHECK(rows[0].Participants == 2);
	CHECK(rows[0].WallNanoseconds >= rows[0].JoinNanoseconds);
	// All of the join is the sleeper's, less what it took to wake.
	CHECK(rows[0].StallNanoseconds >= 15'000'000);
	CHECK(rows[0].StallNanoseconds <= rows[0].JoinNanoseconds);

	engine::parallel::ResetOccupancy();
	OutlastTheCaller(false);
	rows = engine::parallel::Occupancies();
	REQUIRE(rows.size() == 1);
	CHECK(rows[0].LongestNanoseconds >= 20'000'000);
	CHECK(rows[0].BusyNanoseconds >= rows[0].LongestNanoseconds);
	// A busy machine may still take the processor away, and that is stolen time.
	CHECK(rows[0].StallNanoseconds <= rows[0].StolenNanoseconds);

	// A span too short to hand over is counted apart.
	engine::parallel::ResetOccupancy();
	Jobs::For(3, 64, [](size_t, size_t) {});
	rows = engine::parallel::Occupancies();
	REQUIRE(rows.size() == 1);
	CHECK(rows[0].Inline == 1);
	CHECK(rows[0].Pooled == 0);
	CHECK(engine::parallel::OccupancyTable().find("(all)") != std::string::npos);

	engine::parallel::SetOccupancyTracking(false);
	engine::parallel::ResetOccupancy();
	Jobs::Stop();
}
