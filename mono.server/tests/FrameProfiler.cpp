#include "FrameProfiler.hpp"

#include "ProfilerKeys.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/HeapProfile.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("server.frameprofiler")

using engine::core::FrameGraph;
using engine::core::FrameStatistic;
using server::DecodeProfilerKey;
using server::ProfilerKey;

namespace {
	// Every key in `typed`, with whatever is left unfinished at the end.
	std::vector<ProfilerKey> KeysIn(std::string_view typed, size_t &left) {
		std::vector<ProfilerKey> keys;
		while (!typed.empty()) {
			const server::ProfilerKeyPress press = DecodeProfilerKey(typed);
			if (press.Consumed == 0) break;
			typed.remove_prefix(press.Consumed);
			if (press.Pressed != ProfilerKey::None) keys.push_back(press.Pressed);
		}
		left = typed.size();
		return keys;
	}

	struct CollectionOff {
		~CollectionOff() {
			engine::core::DeltaProfile::SetEnabled(false);
			FrameGraph::SetRecentKept(false);
			FrameGraph::SetEnabled(false);
			engine::core::HeapProfile::SetSamplingEnabled(false);
		}
	};
}

TEST_CASE("a terminal's bytes become the frame graph's keys", "[server][profiler]") {
	size_t left = 0;

	CHECK(
		KeysIn("eEqQ", left) ==
		std::vector{ProfilerKey::Next, ProfilerKey::Next, ProfilerKey::Previous, ProfilerKey::Previous}
	);
	CHECK(left == 0);

	// F1 as xterm, rxvt and the Linux console send it.
	for (const std::string_view f1 : {"\x1bOP", "\x1b[11~", "\x1b[[A"}) {
		CHECK(KeysIn(f1, left) == std::vector{ProfilerKey::Save});
		CHECK(left == 0);
		// Split at every byte, as a slow link delivers it.
		for (size_t cut = 1; cut < f1.size(); cut++) {
			CHECK(KeysIn(f1.substr(0, cut), left).empty());
			CHECK(left == cut);
		}
	}

	// Other keys mean nothing, and no letter inside one is taken for Q or E.
	for (const std::string_view other : {"x", " ", "\r", "\x1b[A", "\x1b[12~", "\x1b[1;5Q", "\x1bOQ"}) {
		CHECK(KeysIn(other, left).empty());
		CHECK(left == 0);
	}
	CHECK(KeysIn("\x1b[Ae", left) == std::vector{ProfilerKey::Next});
}

TEST_CASE("a server's profiler steps, collects ticks and saves all four statistics", "[server][profiler]") {
	const CollectionOff off;
	const std::filesystem::path folder =
		std::filesystem::temp_directory_path() / "atomic-server-frame-profiler";
	std::filesystem::remove_all(folder);
	server::FrameProfiler profiler(folder);
	engine::world::Universe worlds;
	REQUIRE(worlds.Create({.Name = engine::core::Name("profiled")}).IsValid());

	// Before it is started a tick costs it nothing and it holds nothing.
	profiler.AfterTick(worlds);
	CHECK_FALSE(profiler.IsRunning());

	profiler.Start(false);
	REQUIRE(profiler.IsRunning());
	REQUIRE(FrameGraph::IsEnabled());
	for (int tick = 0; tick < 4; tick++) {
		FrameGraph::BeginFrame();
		{
			const FrameGraph::Scope scope("profiler-test-work", engine::core::ProfileCategory::Simulation);
			worlds.Tick(1.0f / 60.0f);
			engine::core::Metrics::Count("profiler.test.count", 3);
		}
		FrameGraph::EndFrame();
		profiler.AfterTick(worlds);
	}
	profiler.AfterHeapSample();
	// The server switches the update profiler with it and closes its ticks.
	engine::core::DeltaProfile::SetEnabled(true);
	ENGINE_DELTA("profilertest.work");
	engine::core::DeltaProfile::EndFrame();

	CHECK(profiler.Statistic() == FrameStatistic::Raw);
	profiler.Type("e");
	CHECK(profiler.Statistic() == FrameStatistic::Median);
	profiler.Type("EE");
	CHECK(profiler.Statistic() == FrameStatistic::Maximum);
	profiler.Type("e");
	CHECK(profiler.Statistic() == FrameStatistic::Raw);
	profiler.Type("q");
	CHECK(profiler.Statistic() == FrameStatistic::Maximum);

	std::filesystem::path saved;
	std::string failure;
	REQUIRE(profiler.Save(saved, failure));
	CHECK(failure.empty());
	std::ifstream file(saved);
	const std::string report{std::istreambuf_iterator<char>(file), {}};
	file.close();
	for (const std::string_view heading : {"## raw", "## q50", "## q90", "## max"})
		CHECK(report.find(heading) != std::string::npos);
	CHECK(report.find("profiler-test-work") != std::string::npos);
	CHECK(report.find("profiler.test.count") != std::string::npos);
	CHECK(report.find("places updated something in 1 ticks") != std::string::npos);

	// F1 typed in two halves saves a second file beside the first.
	CHECK(saved.parent_path() == folder);
	const auto reports = [&] {
		return std::distance(
			std::filesystem::directory_iterator(folder), std::filesystem::directory_iterator()
		);
	};
	const auto before = reports();
	profiler.Type("\x1bO");
	CHECK(reports() == before);
	profiler.Type("P");
	CHECK(reports() == before + 1);
	std::filesystem::remove_all(folder);
}
