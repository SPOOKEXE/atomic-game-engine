#include <engine/render/diagnostics/DebugPanels.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

TEST_SUITE_ID("engine.render.debugpanels")
TEST_DEPENDS("engine.render.overlay")
TEST_DEPENDS("engine.core.framegraph")

using Catch::Approx;
using engine::core::FrameSpan;
using engine::core::ProfileCategory;
using engine::render::DebugPanelCloseAction;
using engine::render::DebugPanelCloseAt;
using engine::render::DebugPanelData;
using engine::render::DrawDebugPanels;
using engine::render::FrameStatistics;
using engine::render::OverlayImage;
using engine::render::ProfilerTab;

namespace {
	bool AnyPixelSet(const OverlayImage &image) {
		for (size_t index = 0; index < image.GetByteCount(); index++) {
			if (image.GetPixels()[index] != 0) {
				return true;
			}
		}
		return false;
	}

	// The columns and rows that hold any pixel with alpha, inclusive. An empty image reports
	// Left = width and Bottom = -1.
	struct Extent {
		int Left;
		int Right;
		int Bottom;
	};

	Extent DrawnExtent(const OverlayImage &image) {
		Extent extent{image.GetWidth(), -1, -1};
		for (int y = 0; y < image.GetHeight(); y++) {
			for (int x = 0; x < image.GetWidth(); x++) {
				const size_t at = (static_cast<size_t>(y) * static_cast<size_t>(image.GetWidth()) +
								   static_cast<size_t>(x)) *
								  4;
				if (image.GetPixels()[at + 3] != 0) {
					extent.Left = std::min(extent.Left, x);
					extent.Right = std::max(extent.Right, x);
					extent.Bottom = std::max(extent.Bottom, y);
				}
			}
		}
		return extent;
	}

	FrameSpan Span(const char *name, uint32_t depth, uint32_t parent, float milliseconds, float self) {
		return {
			.Name = name,
			.Depth = depth,
			.Parent = parent,
			.StartMilliseconds = 0.0f,
			.Milliseconds = milliseconds,
			.SelfMilliseconds = self,
			.Category = ProfileCategory::Engine,
		};
	}

	// The top-anchored frame graph's height: one past the last row with anything in it.
	int FramePanelHeight(const std::vector<FrameSpan> &spans, float unmarked) {
		OverlayImage image;
		image.Resize(640, 480);

		DebugPanelData data;
		data.ShowFrameGraph = true;
		data.Tab = ProfilerTab::Frame;
		data.Spans = spans;
		data.FrameMilliseconds = 8.0f;
		data.UnmarkedMilliseconds = unmarked;
		DrawDebugPanels(image, data);
		return DrawnExtent(image).Bottom + 1;
	}
}

TEST_CASE("frame statistics report rates from the frame deltas", "[panels]") {
	{
		// Empty, and a zero or negative delta is refused: 1/0 is the reason for the guard.
		FrameStatistics statistics;
		REQUIRE_FALSE(statistics.HasSamples());
		REQUIRE(statistics.Current() == Approx(0.0f));
		REQUIRE(statistics.Average() == Approx(0.0f));
		statistics.Record(0.0, 0.0f);
		statistics.Record(0.1, -1.0f);
		REQUIRE_FALSE(statistics.HasSamples());
	}
	{
		FrameStatistics statistics;
		for (int frame = 0; frame < 100; frame++) {
			statistics.Record(frame * (1.0 / 60.0), 1.0f / 60.0f);
		}
		REQUIRE(statistics.Current() == Approx(60.0f).margin(0.01));
		REQUIRE(statistics.Average() == Approx(60.0f).margin(0.01));
		REQUIRE(statistics.Minimum() == Approx(60.0f).margin(0.01));
		REQUIRE(statistics.Maximum() == Approx(60.0f).margin(0.01));
		REQUIRE(statistics.Jitter() == Approx(0.0f).margin(0.01));
	}
	{
		// Ninety-nine good frames and one 100 ms hitch: the minimum is the worst frame, so it
		// is what shows the stutter while the average stays high.
		FrameStatistics statistics;
		double now = 0.0;
		for (int frame = 0; frame < 99; frame++) {
			statistics.Record(now, 1.0f / 200.0f);
			now += 1.0 / 200.0;
		}
		statistics.Record(now, 0.1f);
		REQUIRE(statistics.Minimum() == Approx(10.0f).margin(0.1));
		REQUIRE(statistics.Maximum() == Approx(200.0f).margin(0.1));
		REQUIRE(statistics.Average() > 60.0f);
		REQUIRE(statistics.Average() < 200.0f);
	}
	{
		// The average is the mean delta inverted: 10 ms and 30 ms is 50 FPS, where the mean of
		// the rates would say 66.7.
		FrameStatistics statistics;
		statistics.Record(0.0, 0.010f);
		statistics.Record(0.01, 0.030f);
		REQUIRE(statistics.Average() == Approx(50.0f).margin(0.01));
	}
	{
		// Jitter is the mean change between frames: 10, 20, 10 ms is two changes of 10 ms.
		FrameStatistics statistics;
		statistics.Record(0.00, 0.010f);
		statistics.Record(0.01, 0.020f);
		statistics.Record(0.03, 0.010f);
		REQUIRE(statistics.Jitter() == Approx(10.0f).margin(0.01));

		// The panel reads Summarise and the rest of this file reads the accessors.
		statistics.Record(0.047, 0.008f);
		const auto summary = statistics.Summarise();
		REQUIRE(summary.Current == Approx(statistics.Current()));
		REQUIRE(summary.CurrentMilliseconds == Approx(statistics.CurrentMilliseconds()));
		REQUIRE(summary.Minimum == Approx(statistics.Minimum()));
		REQUIRE(summary.Average == Approx(statistics.Average()));
		REQUIRE(summary.Maximum == Approx(statistics.Maximum()));
		REQUIRE(summary.Jitter == Approx(statistics.Jitter()));
	}
	{
		// Clear empties the window and leaves head and count agreeing for the next sample.
		FrameStatistics statistics;
		for (int index = 0; index < 500; index++) {
			statistics.Record(static_cast<double>(index) * 0.001, 0.010f);
		}
		statistics.Clear();
		REQUIRE_FALSE(statistics.HasSamples());
		REQUIRE(statistics.SampleCount() == 0);
		REQUIRE(statistics.Current() == Approx(0.0f));
		statistics.Record(1.0, 0.020f);
		REQUIRE(statistics.SampleCount() == 1);
		REQUIRE(statistics.Current() == Approx(50.0f).margin(0.1));
	}
}

TEST_CASE("the statistics window slides, grows and wraps without losing samples", "[panels]") {
	{
		// A sample older than the window is dropped.
		FrameStatistics statistics;
		statistics.Record(0.0, 0.5f);
		REQUIRE(statistics.SampleCount() == 1);
		statistics.Record(FrameStatistics::WINDOW_SECONDS + 1.0, 1.0f / 60.0f);
		REQUIRE(statistics.SampleCount() == 1);
		REQUIRE(statistics.Minimum() == Approx(60.0f).margin(0.1));
	}
	{
		// Far past the initial capacity, so the storage doubles and the live range wraps.
		FrameStatistics statistics;
		constexpr int COUNT = 5000;
		for (int index = 0; index < COUNT; index++) {
			statistics.Record(static_cast<double>(index) * 0.001, 0.010f);
		}
		REQUIRE(statistics.SampleCount() == COUNT);
		REQUIRE(statistics.Average() == Approx(100.0f).margin(0.1));
		REQUIRE(statistics.Minimum() == Approx(100.0f).margin(0.1));
		REQUIRE(statistics.Maximum() == Approx(100.0f).margin(0.1));
		REQUIRE(statistics.Jitter() == Approx(0.0f).margin(0.001));

		// Slide the window across with a different value, so the answer changes only if the old
		// samples really left.
		for (int index = 0; index < COUNT; index++) {
			statistics.Record(FrameStatistics::WINDOW_SECONDS + static_cast<double>(index) * 0.001, 0.020f);
		}
		REQUIRE(statistics.Average() == Approx(50.0f).margin(0.1));
		REQUIRE(statistics.Minimum() == Approx(50.0f).margin(0.1));
	}
	{
		// After a wrap the newest sample is not the highest index; Current reads the newest.
		FrameStatistics statistics;
		for (int index = 0; index < 600; index++) {
			statistics.Record(static_cast<double>(index) * 0.001, 0.010f);
		}
		statistics.Record(0.601, 0.040f);
		REQUIRE(statistics.Current() == Approx(25.0f).margin(0.1));
		REQUIRE(statistics.CurrentMilliseconds() == Approx(40.0f).margin(0.1));
		REQUIRE(statistics.Minimum() == Approx(25.0f).margin(0.1));
	}
	{
		// The extremes recover when the frame that set them ages out, rather than a cached 2 FPS
		// floor staying for the session.
		FrameStatistics statistics;
		statistics.Record(0.0, 0.500f);
		for (int index = 1; index < 200; index++) {
			statistics.Record(static_cast<double>(index) * 0.010, 0.010f);
		}
		REQUIRE(statistics.Minimum() == Approx(2.0f).margin(0.1));
		statistics.Record(FrameStatistics::WINDOW_SECONDS + 1.0, 0.010f);
		REQUIRE(statistics.Minimum() == Approx(100.0f).margin(0.1));
		REQUIRE(statistics.Maximum() == Approx(100.0f).margin(0.1));
		REQUIRE(statistics.Average() == Approx(100.0f).margin(0.1));
	}
}

TEST_CASE("the running totals match a walk of the window", "[panels]") {
	// Average and Jitter are accumulated as samples arrive and leave. Four thousand varied frames
	// is a little under a minute, so roughly two thirds age out and the ring wraps under the
	// sliding window. Nearly every eviction here triggers `Rescan`; the next case covers the one
	// that does not.
	FrameStatistics statistics;
	std::vector<float> live;
	double now = 0.0;
	for (int index = 0; index < 4000; index++) {
		const float delta = 0.008f + static_cast<float>(index % 7) * 0.001f;
		now += static_cast<double>(delta);
		statistics.Record(now, delta);
		live.push_back(delta);
	}

	// Drop what the window would have dropped, with the comparison `Record` uses; an
	// algebraically rearranged one disagrees by a sample on the boundary.
	std::vector<float> kept;
	double stamp = 0.0;
	for (const float delta : live) {
		stamp += static_cast<double>(delta);
		if (now - stamp <= FrameStatistics::WINDOW_SECONDS) {
			kept.push_back(delta);
		}
	}

	// If nothing aged out, the case measures nothing.
	REQUIRE(kept.size() < live.size());
	REQUIRE(statistics.SampleCount() == kept.size());

	double total = 0.0;
	double change = 0.0;
	for (size_t index = 0; index < kept.size(); index++) {
		total += kept[index];
		if (index > 0) {
			change += std::abs(kept[index] - kept[index - 1]);
		}
	}

	REQUIRE(
		statistics.Average() ==
		Approx(static_cast<float>(static_cast<double>(kept.size()) / total)).margin(0.01)
	);
	REQUIRE(
		statistics.Jitter() ==
		Approx(static_cast<float>(change / static_cast<double>(kept.size() - 1)) * 1000.0f).margin(0.01)
	);
}

TEST_CASE("an eviction that rebuilds nothing still gives up its pair", "[panels]") {
	// An ordinary sample ages out while the extremes stay, so `Rescan` does not run and
	// `ChangeSum` is only as right as the subtraction in `Record`.
	FrameStatistics statistics;
	statistics.Record(0.0, 0.010f); // leaves, and is neither extreme
	statistics.Record(1.0, 0.020f); // the worst frame, and it stays
	statistics.Record(2.0, 0.005f); // the best frame, and it stays
	statistics.Record(3.0, 0.012f);
	statistics.Record(FrameStatistics::WINDOW_SECONDS + 1.0, 0.012f);

	REQUIRE(statistics.SampleCount() == 4);
	// Untouched extremes say no rescan happened.
	REQUIRE(statistics.Minimum() == Approx(1.0f / 0.020f).margin(0.01));
	REQUIRE(statistics.Maximum() == Approx(1.0f / 0.005f).margin(0.01));

	// Three pairs remain. Keeping the departed sample's pair with 0.020 would read 10.67 ms.
	REQUIRE(statistics.Jitter() == Approx((0.015 + 0.007) / 3.0 * 1000.0).margin(0.01));
}

TEST_CASE("panels draw only when shown, and the network panel only with a link", "[panels][network]") {
	OverlayImage image;
	image.Resize(640, 480);

	// Nothing drawn means the renderer skips the upload and the overlay pass.
	DebugPanelData data;
	data.ShowStatistics = false;
	data.ShowFrameGraph = false;
	DrawDebugPanels(image, data);
	REQUIRE_FALSE(image.IsDirty());
	REQUIRE_FALSE(AnyPixelSet(image));

	// A client without a link would read a panel of zeroes as a link that is up and idle, so
	// `Connected` gates the panel even when it is asked for and has numbers in it.
	data.ShowNetwork = true;
	data.Network.Connected = false;
	data.Network.ReceivedBytesPerSecond = 4096.0;
	data.Network.Entities = 512;
	DrawDebugPanels(image, data);
	REQUIRE_FALSE(image.IsDirty());
	REQUIRE_FALSE(AnyPixelSet(image));

	// A link with the panel closed draws nothing either: both switches are needed.
	data.ShowNetwork = false;
	data.Network.Connected = true;
	DrawDebugPanels(image, data);
	REQUIRE_FALSE(image.IsDirty());
	REQUIRE_FALSE(AnyPixelSet(image));

	data.ShowNetwork = true;
	DrawDebugPanels(image, data);
	REQUIRE(image.IsDirty());
	REQUIRE(AnyPixelSet(image));

	// A minimised window has no pixels, and the panels still get asked to draw.
	OverlayImage empty;
	data.ShowStatistics = true;
	data.ShowFrameGraph = true;
	DrawDebugPanels(empty, data);
	REQUIRE_FALSE(empty.IsDirty());
}

TEST_CASE("the network panel does not overlap the statistics panel", "[panels][network]") {
	// F3 is top-left and F4 is top-right in one image; only the right panel's width keeps them
	// apart, so draw each alone and require disjoint columns.
	constexpr int WIDTH = 1280;
	constexpr int HEIGHT = 720;

	DebugPanelData statisticsOnly;
	statisticsOnly.ShowStatistics = true;
	OverlayImage statisticsImage;
	statisticsImage.Resize(WIDTH, HEIGHT);
	DrawDebugPanels(statisticsImage, statisticsOnly);

	DebugPanelData networkOnly;
	networkOnly.ShowNetwork = true;
	networkOnly.Network.Connected = true;
	OverlayImage networkImage;
	networkImage.Resize(WIDTH, HEIGHT);
	DrawDebugPanels(networkImage, networkOnly);

	const int statisticsRight = DrawnExtent(statisticsImage).Right;
	const int networkLeft = DrawnExtent(networkImage).Left;
	REQUIRE(statisticsRight > 0);
	REQUIRE(networkLeft < WIDTH);
	REQUIRE(statisticsRight < networkLeft);
}

TEST_CASE("every tab draws its awkward inputs without dividing by zero", "[panels]") {
	// Each entry is an input a tab has to survive: empty frames, zero lengths, idle or unmarked
	// time larger than the frame, a one-point or all-zero heap plot, and scrolling past the end.
	const std::vector<FrameSpan> nested{
		{.Name = "outer",
		 .Depth = 0,
		 .Parent = engine::core::FrameGraph::NO_PARENT,
		 .StartMilliseconds = 0.0f,
		 .Milliseconds = 8.0f,
		 .SelfMilliseconds = 2.0f,
		 .Category = ProfileCategory::Engine},
		{.Name = "inner",
		 .Depth = 1,
		 .Parent = 0,
		 .StartMilliseconds = 1.0f,
		 .Milliseconds = 6.0f,
		 .SelfMilliseconds = 6.0f,
		 .Category = ProfileCategory::Render},
	};
	const std::vector<FrameSpan> zeroLength{
		Span("outer", 0, engine::core::FrameGraph::NO_PARENT, 0.0f, 0.0f)
	};
	std::vector<FrameSpan> idle{
		Span("acquire swapchain", 0, engine::core::FrameGraph::NO_PARENT, 15.0f, 15.0f)
	};
	idle[0].Category = ProfileCategory::Idle;

	engine::core::Counter counter;
	counter.Name = engine::core::Name("draws");
	counter.Value = 12.0;
	counter.Samples = 6;
	const std::vector<engine::core::Counter> counters{counter};

	const std::vector<engine::core::HeapTreeRow> rows{
		{.Node = 1,
		 .Name = "render",
		 .Depth = 1,
		 .InclusiveBytes = 12 << 20,
		 .SelfBytes = 1 << 20,
		 .LiveBlocks = 40},
		{.Node = 2,
		 .Name = "meshes",
		 .Depth = 2,
		 .InclusiveBytes = 11 << 20,
		 .SelfBytes = 11 << 20,
		 .LiveBlocks = 900},
	};
	const std::vector<engine::core::HeapSample> history{
		{.Seconds = 0.0, .LiveBytes = 4 << 20, .LiveBlocks = 100},
		{.Seconds = 1.0, .LiveBytes = 8 << 20, .LiveBlocks = 400},
		{.Seconds = 2.0, .LiveBytes = 13 << 20, .LiveBlocks = 940},
	};
	const std::vector<engine::core::HeapSample> oneReading{
		{.Seconds = 4.0, .LiveBytes = 1 << 20, .LiveBlocks = 10}
	};
	const std::vector<engine::core::HeapSample> zeroes{
		{.Seconds = 0.0, .LiveBytes = 0, .LiveBlocks = 0},
		{.Seconds = 1.0, .LiveBytes = 0, .LiveBlocks = 0},
	};
	const std::vector<engine::core::HeapGrowth> growth{
		{.Path = "render;meshes", .Node = 2, .BytesPerSecond = 4.5e6, .Fit = 0.99},
	};
	const std::vector<uint64_t> gpuHistory{32 << 20, 48 << 20, 64 << 20};

	const auto draws = [](const DebugPanelData &data) {
		OverlayImage image;
		image.Resize(640, 480);
		DrawDebugPanels(image, data);
		return image.IsDirty();
	};

	DebugPanelData statistics;
	statistics.ShowStatistics = true;
	REQUIRE(draws(statistics));

	// An empty frame graph is the state right after F5 is pressed, on every tab.
	for (uint8_t index = 0; index < static_cast<uint8_t>(ProfilerTab::Count); index++) {
		DebugPanelData data;
		data.ShowFrameGraph = true;
		data.Tab = static_cast<ProfilerTab>(index);
		REQUIRE(engine::render::GetProfilerTabName(data.Tab) != "?");
		REQUIRE(draws(data));
	}

	DebugPanelData frame;
	frame.ShowFrameGraph = true;
	frame.Tab = ProfilerTab::Frame;
	frame.Spans = nested;
	frame.FrameMilliseconds = 8.0f;
	REQUIRE(draws(frame));
	frame.Spans = zeroLength;
	frame.FrameMilliseconds = 0.0f;
	REQUIRE(draws(frame));

	DebugPanelData counterTab;
	counterTab.ShowFrameGraph = true;
	counterTab.Tab = ProfilerTab::Counters;
	counterTab.Counters = counters;
	counterTab.FrameMilliseconds = 8.0f;
	REQUIRE(draws(counterTab));

	// Category bars are drawn against busy time, so an idle bar would be nine panels wide.
	DebugPanelData categories;
	categories.ShowFrameGraph = true;
	categories.Tab = ProfilerTab::Categories;
	categories.Spans = idle;
	categories.FrameMilliseconds = 16.7f;
	categories.IdleMilliseconds = 15.0f;
	REQUIRE(draws(categories));
	categories.Spans = {};
	categories.IdleMilliseconds = 0.0f;
	categories.FrameMilliseconds = 8.0f;
	categories.UnmarkedMilliseconds = 6.0f;
	REQUIRE(draws(categories));
	// Not reachable through FrameGraph, which clamps, but reachable by anyone filling the struct.
	categories.FrameMilliseconds = 1.0f;
	categories.UnmarkedMilliseconds = 100.0f;
	REQUIRE(draws(categories));

	// A release build has no hooks; the tab says so rather than reporting zero bytes.
	DebugPanelData heap;
	heap.ShowFrameGraph = true;
	heap.Tab = ProfilerTab::Heap;
	heap.HeapCompiledIn = false;
	REQUIRE(draws(heap));

	heap.HeapCompiledIn = true;
	heap.HeapRows = rows;
	heap.HeapHistory = history;
	heap.HeapGrowth = growth;
	heap.HeapHistorySeconds = 2.0;
	heap.Heap.LiveBytes = 13 << 20;
	heap.Heap.LiveBlocks = 940;
	heap.Heap.PeakBytes = 20 << 20;
	heap.Heap.Nodes = 3;
	heap.GpuHeapLiveBytes = 64 << 20;
	heap.GpuHeapPeakBytes = 80 << 20;
	heap.GpuBufferBytes = 12 << 20;
	heap.GpuTransferBufferBytes = 4 << 20;
	heap.GpuTextureBytes = 48 << 20;
	heap.GpuHeapHistory = gpuHistory;
	REQUIRE(draws(heap));

	heap.Scroll = 500;
	REQUIRE(draws(heap));
	heap.Scroll = 0;

	DebugPanelData plot;
	plot.ShowFrameGraph = true;
	plot.Tab = ProfilerTab::Heap;
	plot.HeapCompiledIn = true;
	plot.HeapHistory = oneReading;
	REQUIRE(draws(plot));
	plot.HeapHistory = zeroes;
	REQUIRE(draws(plot));
}

TEST_CASE("the frame panel grows one row per span and keeps the unmarked row", "[panels]") {
	const auto NO_PARENT = engine::core::FrameGraph::NO_PARENT;

	// A deeper frame makes a taller panel rather than a fixed half-screen rectangle.
	const std::vector<FrameSpan> shallow{Span("a", 0, NO_PARENT, 8.0f, 8.0f)};
	std::vector<FrameSpan> deep = shallow;
	for (uint32_t depth = 1; depth <= 6; depth++) {
		deep.push_back(Span("b", depth, depth - 1, 8.0f, 0.0f));
	}
	REQUIRE(FramePanelHeight(deep, 0.0f) > FramePanelHeight(shallow, 0.0f));

	// The unmarked row and the header are pinned above the body; leaving them out of the height
	// budget clips the last span. One more span is one more row, every time.
	const auto heightOf = [NO_PARENT](size_t count) {
		std::vector<FrameSpan> spans(count, Span("span", 0, NO_PARENT, 1.0f, 1.0f));
		return FramePanelHeight(spans, 8.0f - static_cast<float>(count));
	};
	const int step = heightOf(2) - heightOf(1);
	REQUIRE(step > 0);
	for (size_t count = 2; count < 8; count++) {
		REQUIRE(heightOf(count + 1) - heightOf(count) == step);
	}

	// Zero unmarked time is a reading, so the row is drawn for it too.
	REQUIRE(FramePanelHeight(shallow, 0.0f) == FramePanelHeight(shallow, 4.0f));
}

TEST_CASE("every tab is named on the strip, whichever is open", "[panels]") {
	const auto widthOf = [](ProfilerTab tab) {
		OverlayImage image;
		image.Resize(900, 480);
		DebugPanelData data;
		data.ShowFrameGraph = true;
		data.Tab = tab;
		data.FrameMilliseconds = 8.0f;
		DrawDebugPanels(image, data);
		return DrawnExtent(image).Right + 1;
	};

	// All names are drawn and only the chip moves, so the strip width does not change.
	const int frame = widthOf(ProfilerTab::Frame);
	REQUIRE(frame > 0);
	REQUIRE(widthOf(ProfilerTab::Counters) == frame);
	REQUIRE(widthOf(ProfilerTab::Systems) == frame);
}

TEST_CASE("the frame panel lights the statistic it shows", "[panels]") {
	const auto draw = [](engine::core::FrameStatistic statistic, ProfilerTab tab, int width) {
		OverlayImage image;
		image.Resize(width, 480);
		DebugPanelData data;
		data.ShowFrameGraph = true;
		data.Tab = tab;
		data.Statistic = statistic;
		data.FrameMilliseconds = 8.0f;
		DrawDebugPanels(image, data);
		return std::vector<uint8_t>(
			image.GetPixels(), image.GetPixels() + static_cast<ptrdiff_t>(width) * 480 * 4
		);
	};
	// A different word lit on every tab, and no overrun where the hint has no room.
	for (const ProfilerTab tab : {ProfilerTab::Frame, ProfilerTab::Counters, ProfilerTab::Heap}) {
		for (const int width : {900, 60}) {
			const auto raw = draw(engine::core::FrameStatistic::Raw, tab, width);
			CHECK(raw == draw(engine::core::FrameStatistic::Raw, tab, width));
			CHECK(raw != draw(engine::core::FrameStatistic::Median, tab, width));
		}
		CHECK(
			draw(engine::core::FrameStatistic::Ninetieth, tab, 900) !=
			draw(engine::core::FrameStatistic::Maximum, tab, 900)
		);
	}
}

TEST_CASE("busy time is the frame less the waiting, never negative", "[panels]") {
	// A span costing 0.85 ms of a vsynced 16.7 ms frame that waited 15 is half the work.
	DebugPanelData data;
	data.FrameMilliseconds = 16.7f;
	data.IdleMilliseconds = 15.0f;
	REQUIRE(data.BusyMilliseconds() == Approx(1.7f).margin(0.01));

	// Frame and idle come from different clocks; idle past the frame must not invert every share.
	data.FrameMilliseconds = 4.0f;
	data.IdleMilliseconds = 9.0f;
	REQUIRE(data.BusyMilliseconds() == Approx(4.0f));

	data.FrameMilliseconds = 2.5f;
	data.IdleMilliseconds = 0.0f;
	REQUIRE(data.BusyMilliseconds() == Approx(2.5f));
}

TEST_CASE("close buttons stay attached to visible debug panels at display scales", "[panels][interaction]") {
	struct Display {
		int Width;
		int Height;
		int Scale;
	};
	constexpr std::array<Display, 3> DISPLAYS{{{1280, 720, 2}, {1920, 1080, 2}, {2560, 1440, 3}}};
	constexpr std::array<DebugPanelCloseAction, 3> ACTIONS{
		DebugPanelCloseAction::Statistics,
		DebugPanelCloseAction::Network,
		DebugPanelCloseAction::FrameGraph,
	};

	for (const Display display : DISPLAYS) {
		OverlayImage image;
		image.Resize(display.Width, display.Height);

		DebugPanelData data;
		data.ShowStatistics = true;
		data.ShowNetwork = true;
		data.Network.Connected = true;
		data.ShowFrameGraph = true;
		data.TickRate = 60.0;
		data.Scale = display.Scale;
		DrawDebugPanels(image, data);

		for (const DebugPanelCloseAction action : ACTIONS) {
			bool found = false;
			for (int y = 0; y < display.Height && !found; y++) {
				for (int x = 0; x < display.Width; x++) {
					if (DebugPanelCloseAt(data, display.Width, display.Height, x, y) != action) {
						continue;
					}

					const size_t pixel = (static_cast<size_t>(y) * static_cast<size_t>(display.Width) +
										  static_cast<size_t>(x)) *
										 4;
					REQUIRE(image.GetPixels()[pixel] > image.GetPixels()[pixel + 1] * 2);
					found = true;
					break;
				}
			}
			CHECK(found);
		}

		CHECK(DebugPanelCloseAt(data, display.Width, display.Height, 0, 0) == DebugPanelCloseAction::None);
	}
}

TEST_CASE("the frame graph row exposes partial GPU mark accounting", "[panels][profile]") {
	OverlayImage image;
	image.Resize(800, 480);
	DebugPanelData data;
	data.ShowFrameGraph = true;
	data.FrameMilliseconds = 16.0f;
	data.HistorySeconds = 5.0;

	DrawDebugPanels(image, data);
	const std::vector<uint8_t> complete(image.GetPixels(), image.GetPixels() + image.GetByteCount());

	data.DroppedGpuMarks = 2;
	DrawDebugPanels(image, data);
	CHECK_FALSE(std::equal(complete.begin(), complete.end(), image.GetPixels()));
}

TEST_CASE("a panel drawn over another leaves nothing of it", "[panels]") {
	// The frame graph is not cleared before it is drawn, so whatever stood there has to go under it.
	std::vector<FrameSpan> many, few;
	for (uint32_t index = 0; index < 30; index++)
		many.push_back(Span("something.with-a-long-name", index % 4, 0, 6.0f, 1.0f));
	few.push_back(Span("one", 0, 0, 1.0f, 1.0f));

	std::vector<DebugPanelData> shown(5);
	shown[0].ShowFrameGraph = shown[1].ShowFrameGraph = shown[2].ShowFrameGraph = true;
	shown[0].Spans = many;
	shown[1].Spans = few;
	shown[2].Spans = many;
	shown[2].ShowStatistics = shown[3].ShowStatistics = true;
	shown[1].ShowNetwork = shown[4].ShowNetwork = true;
	shown[1].Network.Connected = shown[4].Network.Connected = true;
	for (DebugPanelData &data : shown)
		data.FrameMilliseconds = 8.0f;

	const auto bytes = [](const OverlayImage &image) {
		return std::vector<uint8_t>(image.GetPixels(), image.GetPixels() + image.GetByteCount());
	};
	OverlayImage image;
	image.Resize(900, 480);
	for (size_t before = 0; before < shown.size(); before++)
		for (size_t after = 0; after < shown.size(); after++) {
			INFO(before << " then " << after);
			DrawDebugPanels(image, shown[before]);
			image.MarkUploaded();
			DrawDebugPanels(image, shown[after]);
			OverlayImage fresh;
			fresh.Resize(900, 480);
			DrawDebugPanels(fresh, shown[after]);
			CHECK(bytes(image) == bytes(fresh));
		}
}
