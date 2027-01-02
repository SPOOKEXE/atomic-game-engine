#include "History.hpp"

#include <engine/core/Metrics.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.dashboard.history")

using Catch::Approx;
using engine::core::Counter;
using engine::core::Name;
using engine::dashboard::Column;
using engine::dashboard::CounterHistory;
using engine::dashboard::LinkHistory;
using engine::dashboard::LinkRow;
using engine::dashboard::LiveHistory;
using engine::dashboard::LivePoint;
using engine::dashboard::Rate;
using engine::dashboard::WorldHistory;
using engine::dashboard::WorldRow;

TEST_CASE("a rate covers the last second and starts again when the total falls", "[dashboard]") {
	Rate rate;
	CHECK(std::isnan(rate.Add(0.0, 1000.0)));
	CHECK(rate.Add(0.25, 1015.0) == Approx(60.0f));
	CHECK(rate.Add(0.5, 1030.0) == Approx(60.0f));
	// Nothing more happens, and a second later the rate says so.
	CHECK(rate.Add(1.0, 1030.0) == Approx(30.0f));
	CHECK(rate.Add(1.5, 1030.0) == Approx(0.0f));
	// The same moment twice is no reading.
	CHECK(rate.Add(1.5, 5000.0) == Approx(0.0f));
	CHECK(std::isnan(rate.Add(2.0, 3.0)));
}

TEST_CASE("a page gets the points it has not seen, and all after a restart", "[dashboard]") {
	LiveHistory live;
	CHECK(live.After(0).empty());
	for (int index = 0; index < 5; index++) {
		LivePoint point;
		point[Column::Time] = static_cast<float>(index);
		live.Add(point);
	}
	CHECK(live.After(0).size() == 5);
	CHECK(live.After(5).empty());
	const auto last = live.After(3);
	REQUIRE(last.size() == 2);
	CHECK(last[0][Column::Time] == Approx(3.0f));
	CHECK(std::isnan(last[0][Column::Gpu]));
	// The page knew another run of the program with more points.
	CHECK(live.After(900).size() == 5);

	for (size_t index = 0; index < LiveHistory::MAXIMUM_POINTS; index++)
		live.Add({});
	CHECK(live.After(0).size() == LiveHistory::MAXIMUM_POINTS);
}

TEST_CASE("worlds and links keep their rates by name and leave nothing behind", "[dashboard]") {
	WorldHistory history;
	std::vector<WorldRow> worlds(2);
	worlds[0].Name = "town";
	worlds[1].Name = "cave";
	worlds[0].Components = {{"Position", 5, 60}};
	history.Add(1.0, worlds);
	worlds[0].Ticks = 30;
	worlds[1].Ticks = 5;
	worlds[0].DroppedTicks = 2;
	worlds[0].Components.clear();
	history.Add(1.5, worlds);
	REQUIRE(history.Find("town") != nullptr);
	CHECK(history.Find("town")->Ticks.Value() == Approx(60.0f));
	CHECK(history.Find("town")->Dropped.Value() == Approx(4.0f));
	CHECK(history.Find("town")->Points.size() == 2);
	// The details of the sample before stay until newer ones come.
	CHECK(history.Find("town")->Components.size() == 1);
	CHECK(history.Find("cave")->Ticks.Value() == Approx(10.0f));
	worlds.pop_back();
	history.Add(2.0, worlds);
	CHECK(history.Find("cave") == nullptr);

	LinkHistory links;
	std::vector<LinkRow> rows(1);
	rows[0].Name = "client 1";
	links.Add(1.0, rows);
	rows[0].BytesSent = 5000;
	links.Add(1.5, rows);
	REQUIRE(links.Find("client 1") != nullptr);
	CHECK(links.Find("client 1")->Sent.Value() == Approx(10'000.0f));
	links.Add(2.0, {});
	CHECK(links.Find("client 1") == nullptr);
}

TEST_CASE("counters a program empties every frame are read as rates all the same", "[dashboard]") {
	CounterHistory history;
	std::array<Counter, 1> frame{Counter{Name("dashboard.test.draws"), 10.0, 2, false}};
	history.Keep(frame);
	history.Tick(100.0);
	// Too early for another snapshot.
	history.Tick(102.0);
	for (int index = 0; index < 5; index++)
		history.Keep(frame);
	const auto rows = history.Read(110.0, 10.0);
	REQUIRE(rows.size() == 1);
	CHECK(rows[0].Name.Text() == "dashboard.test.draws");
	CHECK(rows[0].Total == Approx(60.0));
	CHECK(rows[0].PerSecond == Approx(5.0));
	CHECK(rows[0].SamplesPerSecond == Approx(1.0));

	// A shorter part begins at a later snapshot.
	history.Tick(110.0);
	history.Keep(frame);
	CHECK(history.Read(115.0, 5.0)[0].PerSecond == Approx(2.0));
}
