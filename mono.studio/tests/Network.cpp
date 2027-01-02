// The rate arithmetic behind the Network panel.
//
// **Reachable headlessly because none of it needs a frame**, which is the same
// split `cdn::Dashboard` draws against its terminal: the panel is imgui and the
// thing that can be *wrong* is a ring buffer and a division. A rate that reads
// low, reads zero while a transfer is moving, or spikes on the frame the panel
// opens is a number somebody makes a decision on, and none of those failures
// needs a window to reproduce.

#include "NetworkTotals.hpp"

#include <engine/core/FrameGraph.hpp>
#include <engine/replication/LinkHistory.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <string_view>
#include <studio/Editor.hpp>
#include <vector>

TEST_SUITE_ID("studio.network")

using studio::NetworkRates;
using studio::NetworkSamples;

TEST_CASE("the network rate is measured over a bounded window per direction", "[studio][network]") {
	SECTION("there is no rate until there is a window") {
		NetworkSamples samples;

		// **Zero samples and one sample both answer "no window".** A panel drawing
		// a zero here would be saying "idle", which is a different claim from "not
		// measured yet" and the wrong one on the frame it opens.
		CHECK(samples.Rates().WindowSeconds == 0.0);

		samples.Observe(0.0, 1000, 0);
		CHECK(samples.Rates().WindowSeconds == 0.0);
		CHECK(samples.Rates().DownPerSecond == 0.0);
	}

	SECTION("the first observation seeds rather than measuring") {
		// **A client that has been running for a while has a large total**, and a
		// ring whose first sample counted all of it would show one enormous spike
		// on the frame the panel is first opened - which is exactly the moment
		// somebody is deciding whether to believe the number.
		NetworkSamples samples;
		samples.Observe(120.0, 500'000'000, 0);
		samples.Observe(121.0, 500'000'000, 0);

		const NetworkRates rates = samples.Rates();
		CHECK(rates.WindowSeconds == Catch::Approx(1.0));
		CHECK(rates.DownPerSecond == Catch::Approx(0.0));
	}

	SECTION("a rate is what crossed inside the window") {
		NetworkSamples samples;
		for (int second = 0; second <= 4; second++) {
			samples.Observe(static_cast<double>(second), static_cast<uint64_t>(second) * 2048, 0);
		}

		const NetworkRates rates = samples.Rates();
		CHECK(rates.WindowSeconds == Catch::Approx(4.0));
		CHECK(rates.DownPerSecond == Catch::Approx(2048.0));
	}

	SECTION("samples closer together than the interval are dropped") {
		// A panel is drawn sixty times a second and the ring holds seconds, so most
		// calls have to do nothing at all - otherwise the window would be a sixth
		// of a second and the rate would be one frame's noise.
		NetworkSamples samples;
		samples.Observe(0.0, 0, 0);
		for (int frame = 1; frame < 60; frame++) {
			samples.Observe(static_cast<double>(frame) / 60.0, static_cast<uint64_t>(frame) * 10, 0);
		}
		CHECK(samples.Filled == 1);

		samples.Observe(1.0, 600, 0);
		CHECK(samples.Filled == 2);
		CHECK(samples.Rates().DownPerSecond == Catch::Approx(600.0));
	}

	SECTION("the window stops growing once the ring is full") {
		// **Bounded, which is the whole reason it is a ring.** An editor left open
		// for a day must not accumulate a day of samples, and the window it reports
		// must stay the few seconds a person is actually looking at.
		NetworkSamples samples;
		for (int second = 0; second < 100; second++) {
			samples.Observe(static_cast<double>(second), static_cast<uint64_t>(second) * 100, 0);
		}

		CHECK(samples.Filled == NetworkSamples::CAPACITY);

		const NetworkRates rates = samples.Rates();
		CHECK(rates.WindowSeconds == Catch::Approx(static_cast<double>(NetworkSamples::CAPACITY - 1)));

		// Still the right rate: a full ring measures the same slope a partial one
		// does, over a shorter span.
		CHECK(rates.DownPerSecond == Catch::Approx(100.0));
	}

	SECTION("a transfer that stops reads as zero rather than as its total") {
		// **The failure that makes a total useless.** Bytes-since-start divided by
		// uptime never returns to zero, so a panel built on one says a finished
		// download is still moving - for as long as the editor stays open.
		NetworkSamples samples;
		for (int second = 0; second < 4; second++) {
			samples.Observe(static_cast<double>(second), static_cast<uint64_t>(second) * 5000, 0);
		}
		CHECK(samples.Rates().DownPerSecond == Catch::Approx(5000.0));

		// Nothing moves for the length of the ring.
		for (int second = 4; second < 4 + static_cast<int>(NetworkSamples::CAPACITY); second++) {
			samples.Observe(static_cast<double>(second), 15000, 0);
		}
		CHECK(samples.Rates().DownPerSecond == Catch::Approx(0.0));
	}

	SECTION("up and down are measured apart") {
		// One direction being busy must not make the other look busy: an upload
		// running while nothing downloads is the ordinary state of seeding an
		// origin, and a panel that reported it as both would be unreadable.
		NetworkSamples samples;
		for (int second = 0; second < 3; second++) {
			samples.Observe(static_cast<double>(second), 4096, static_cast<uint64_t>(second) * 300);
		}

		const NetworkRates rates = samples.Rates();
		CHECK(rates.DownPerSecond == Catch::Approx(0.0));
		CHECK(rates.UpPerSecond == Catch::Approx(300.0));
	}
}

TEST_CASE("a stage's cost of one run, of the newest frame and in total are apart", "[studio][network]") {
	constexpr uint32_t NONE = engine::core::FrameGraph::NO_PARENT;
	const auto span = [](const char *name, uint32_t parent, float milliseconds, bool reported = false) {
		studio::DiagnosticSpan made;
		made.Name = name;
		made.Parent = parent;
		made.Milliseconds = milliseconds;
		made.SelfMilliseconds = milliseconds;
		made.Reported = reported;
		return made;
	};
	studio::StageTotals totals;
	const auto held = [&](std::string_view name) {
		const std::vector<const studio::StageRow *> rows = totals.Rows();
		return std::ranges::any_of(rows, [&](const studio::StageRow *row) { return row->Name == name; });
	};

	// Two ticks in one frame. The gather of a worker is another row than the one measured.
	const std::vector<studio::DiagnosticSpan> busy = {
		span("publish", NONE, 4.0f),
		span("survey", 0, 1.0f),
		span("survey", 0, 2.0f),
		span("sign", NONE, 3.0f),
		span("survey", 3, 5.0f),
		span("survey", 0, 8.0f, true),
	};
	totals.Observe(busy, 16.0f);
	REQUIRE(totals.Rows().size() == 5);
	// Each before those inside it, whatever order they came in.
	CHECK(totals.Rows()[0]->Name == "publish");
	CHECK(totals.Rows()[1]->Name == "survey");
	CHECK(totals.Rows()[1]->Depth == 1);
	CHECK(totals.Rows()[2]->Reported);
	CHECK(totals.Rows()[3]->Name == "sign");
	CHECK(totals.Rows()[4]->Parent != totals.Rows()[1]->Parent);

	const studio::StageRow *survey = totals.Rows()[1];
	CHECK(survey->Runs == 2);
	CHECK(survey->FrameMilliseconds == Catch::Approx(3.0));
	CHECK(survey->MillisecondsPerRun() == Catch::Approx(1.5));

	// A frame without a tick: this frame reads nothing, and one run costs what it did.
	totals.Observe({}, 4.0f);
	survey = totals.Rows()[1];
	CHECK(survey->FrameMilliseconds == 0.0f);
	CHECK(survey->TotalMilliseconds == Catch::Approx(3.0));
	CHECK(survey->MillisecondsPerRun() == Catch::Approx(1.5));
	CHECK(totals.Frames() == 2);
	CHECK(totals.Seconds() == Catch::Approx(0.02));

	// Names have no end and the rows do. What is inside a stage left out is left out too.
	totals.Clear();
	CHECK(totals.Rows().empty());
	CHECK(totals.Frames() == 0);
	std::vector<studio::DiagnosticSpan> many;
	for (size_t index = 0; index < studio::StageTotals::MAXIMUM_ROWS + 1; index++)
		many.push_back(span(("world " + std::to_string(index)).c_str(), NONE, 1.0f));
	many.push_back(span("lost", static_cast<uint32_t>(many.size() - 1), 1.0f));
	totals.Observe(many, 1.0f);
	CHECK(totals.Rows().size() == studio::StageTotals::MAXIMUM_ROWS);
	CHECK_FALSE(held("lost"));
	CHECK(held("world 0"));
}

TEST_CASE("the links of a play are added up, and one without a window is not", "[studio][network]") {
	using engine::replication::LinkHistory;
	using engine::replication::LinkSample;
	const auto carried = [](uint64_t down, uint64_t up) {
		LinkHistory history;
		for (int second = 1; second <= 3; second++) {
			LinkSample sample;
			sample.AtSeconds = second;
			sample.Link.BytesReceived = down * static_cast<uint64_t>(second);
			sample.Link.BytesSent = up * static_cast<uint64_t>(second);
			history.Add(sample);
		}
		return history;
	};
	const LinkHistory first = carried(1000, 10);
	const LinkHistory second = carried(500, 20);
	const LinkHistory joining;

	const std::vector<const LinkHistory *> links = {&first, nullptr, &joining, &second};
	const NetworkRates rates = studio::PlayTraffic(links);
	CHECK(rates.DownPerSecond == Catch::Approx(1500.0));
	CHECK(rates.UpPerSecond == Catch::Approx(30.0));
	CHECK(rates.WindowSeconds == Catch::Approx(1.0));

	const std::vector<const LinkHistory *> unmeasured = {&joining};
	CHECK(studio::PlayTraffic(unmeasured).WindowSeconds == 0.0);
	CHECK(studio::PlayTraffic({}).WindowSeconds == 0.0);
}

TEST_CASE("content nobody has is counted in full and listed in part", "[studio][network]") {
	studio::MissingContent missing;
	for (size_t index = 0; index < studio::MissingContent::LISTED + 10; index++)
		missing.Note("meshes/" + std::to_string(index));
	CHECK(missing.Count == studio::MissingContent::LISTED + 10);
	REQUIRE(missing.Names.size() == studio::MissingContent::LISTED);
	CHECK(missing.Names.front() == "meshes/0");
}
