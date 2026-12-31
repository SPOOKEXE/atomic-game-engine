#include <engine/core/FrameReaders.hpp>
#include <engine/core/GpuFrameGraph.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.core.gpuframegraph")

using engine::core::GpuFrameGraph;
using engine::core::GpuFrameSample;

TEST_CASE("gpu frame graph keeps nothing while disabled", "[gpuframegraph]") {
	GpuFrameGraph::SetEnabled(false);
	GpuFrameGraph::Report("ignored", 1.0f);
	GpuFrameGraph::EndDeviceFrame();
	GpuFrameSample sample;
	GpuFrameGraph::Drain(sample);
	CHECK(sample.Spans.empty());
	CHECK(sample.Frames == 0);
}

TEST_CASE("gpu frame graph drains each reported range once, per device frame", "[gpuframegraph]") {
	GpuFrameGraph::SetEnabled(true);
	GpuFrameGraph::Report("gpu shadow", 2.0f, 0.5f);
	GpuFrameGraph::Report("gpu opaque", 4.0f);
	GpuFrameGraph::EndDeviceFrame();
	GpuFrameGraph::Report("gpu opaque", 6.0f);
	GpuFrameGraph::EndDeviceFrame();
	GpuFrameGraph::ReportDropped(3);

	GpuFrameSample sample;
	GpuFrameGraph::Drain(sample);
	REQUIRE(sample.Spans.size() == 3);
	CHECK(sample.Frames == 2);
	CHECK(sample.Milliseconds == 6.0f);
	CHECK(sample.Dropped == 3);
	CHECK(sample.LastFrame == std::pair<size_t, size_t>{2, 3});
	// A range with no start is placed after those that have one, and a new
	// device frame starts at zero again.
	CHECK(sample.Spans[1].StartMilliseconds == 2.5f);
	CHECK(sample.Spans[2].StartMilliseconds == 0.0f);
	CHECK(sample.Spans[0].Name == "gpu shadow");
	CHECK(sample.Spans[0].Reported);
	CHECK(sample.Spans[0].Category == engine::core::ProfileCategory::Gpu);

	GpuFrameGraph::Drain(sample);
	CHECK(sample.Spans.empty());
	CHECK(sample.Frames == 0);
	GpuFrameGraph::SetEnabled(false);
}

TEST_CASE("a range with no start never lies over the passes of its frame", "[gpuframegraph]") {
	GpuFrameGraph::SetEnabled(true);
	// Reported first, as a producer with command buffers of its own does.
	GpuFrameGraph::Report("gpu imagegraph", 3.0f);
	GpuFrameGraph::Report("gpu shadow", 1.0f, 0.0f);
	GpuFrameGraph::Report("gpu clouds", 2.0f, 1.0f);
	GpuFrameGraph::Report("gpu imagegraph", 1.0f);
	GpuFrameGraph::EndDeviceFrame();
	GpuFrameSample sample;
	GpuFrameGraph::Drain(sample);
	REQUIRE(sample.Spans.size() == 4);
	CHECK(sample.Spans[0].StartMilliseconds == 3.0f);
	CHECK(sample.Spans[1].StartMilliseconds == 0.0f);
	CHECK(sample.Spans[2].StartMilliseconds == 1.0f);
	CHECK(sample.Spans[3].StartMilliseconds == 6.0f);
	GpuFrameGraph::SetEnabled(false);
}

TEST_CASE("a timed frame holds no work of the frames that were not timed", "[gpuframegraph]") {
	GpuFrameGraph::SetEnabled(true);
	// One frame in four is timed, and a graph moves on every one of them.
	for (int frame = 0; frame < 8; frame++) {
		GpuFrameGraph::Report("gpu imagegraph nebula#image", 0.5f);
		GpuFrameGraph::Report("gpu imagegraph nebula#image publish", 0.25f);
		if (frame % 4 != 3) {
			GpuFrameGraph::SkipDeviceFrame();
			continue;
		}
		GpuFrameGraph::Report("gpu opaque", 1.0f, 0.0f);
		GpuFrameGraph::EndDeviceFrame();
	}
	GpuFrameSample sample;
	GpuFrameGraph::Drain(sample);
	CHECK(sample.Frames == 2);
	REQUIRE(sample.Spans.size() == 6);
	CHECK(sample.Milliseconds == 1.75f);
	CHECK(sample.LastFrame == std::pair<size_t, size_t>{3, 6});
	CHECK(sample.Spans[3].StartMilliseconds == 1.0f);
	CHECK(sample.Spans[4].StartMilliseconds == 1.5f);

	// What a drain took is not taken back.
	GpuFrameGraph::Report("gpu imagegraph nebula#image", 0.5f);
	GpuFrameGraph::Drain(sample);
	GpuFrameGraph::SkipDeviceFrame();
	CHECK(sample.Spans.size() == 1);
	GpuFrameGraph::SetEnabled(false);
}

TEST_CASE("disabling the gpu frame graph forgets undrained ranges", "[gpuframegraph]") {
	GpuFrameGraph::SetEnabled(true);
	GpuFrameGraph::Report("gpu late", 1.0f);
	GpuFrameGraph::SetEnabled(false);
	GpuFrameGraph::SetEnabled(true);
	GpuFrameSample sample;
	GpuFrameGraph::Drain(sample);
	CHECK(sample.Spans.empty());
	GpuFrameGraph::SetEnabled(false);
}

TEST_CASE("a reader sees every device frame beside the panel that drains", "[gpuframegraph]") {
	std::vector<std::pair<std::string, float>> read;
	size_t frames = 0;
	engine::core::SetGpuFrameReader([&](std::span<const engine::core::FrameSpan> ranges) {
		frames++;
		read.clear();
		for (const auto &range : ranges)
			read.emplace_back(range.Name, range.StartMilliseconds);
	});
	GpuFrameGraph::SetEnabled(true);
	GpuFrameGraph::Report("gpu late", 0.5f);
	GpuFrameGraph::Report("gpu opaque", 1.0f, 0.0f);
	GpuFrameGraph::EndDeviceFrame();
	CHECK(frames == 1);
	REQUIRE(read.size() == 2);
	// Placed before it is handed over, as a drain would have it.
	CHECK(read[0] == std::pair<std::string, float>{"gpu late", 1.0f});
	GpuFrameSample sample;
	GpuFrameGraph::Drain(sample);
	CHECK(sample.Spans.size() == 2);

	// Nobody drains from here on, and nothing is refused for that.
	constexpr size_t RANGES = 1000;
	constexpr size_t FRAMES = 200;
	for (size_t frame = 0; frame < FRAMES; frame++) {
		for (size_t range = 0; range < RANGES; range++)
			GpuFrameGraph::Report("gpu opaque", 1.0f, 0.0f);
		GpuFrameGraph::EndDeviceFrame();
	}
	CHECK(frames == FRAMES + 1);
	CHECK(read.size() == RANGES);
	GpuFrameGraph::Drain(sample);
	CHECK(sample.Dropped == 0);
	CHECK(sample.Spans.size() < 65536);
	CHECK(sample.LastFrame.second - sample.LastFrame.first == RANGES);
	CHECK(sample.LastFrame.second == sample.Spans.size());

	engine::core::SetGpuFrameReader({});
	GpuFrameGraph::Report("gpu opaque", 1.0f, 0.0f);
	GpuFrameGraph::EndDeviceFrame();
	CHECK(frames == FRAMES + 1);
	GpuFrameGraph::SetEnabled(false);
}
