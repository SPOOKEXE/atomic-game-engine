#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/FrameWindow.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.core.framewindow")
TEST_DEPENDS("engine.core.framegraph")
TEST_TIER("fast")

using namespace engine::core;
using Catch::Approx;

namespace {
	constexpr uint32_t ROOT = FrameGraph::NO_PARENT;
	constexpr std::array STATISTICS{
		FrameStatistic::Raw,
		FrameStatistic::Median,
		FrameStatistic::Ninetieth,
		FrameStatistic::Maximum,
	};

	FrameSpan
	Span(std::string_view name, uint32_t parent, uint32_t depth, float total, float self, float idle = 0.0f) {
		FrameSpan span;
		span.Name = name;
		span.Parent = parent;
		span.Depth = depth;
		span.Milliseconds = total;
		span.SelfMilliseconds = self;
		span.IdleMilliseconds = idle;
		return span;
	}

	AnalysedFrame Frame(const std::vector<FrameSpan> &spans, float total, float idle = 0.0f) {
		return {.Spans = spans, .Counts = {}, .Milliseconds = total, .IdleMilliseconds = idle};
	}

	const FrameSpan *Find(const FrameReading &reading, std::string_view name, size_t skip = 0) {
		for (const FrameSpan &span : reading.Spans)
			if (span.Name == name && skip-- == 0) return &span;
		return nullptr;
	}

	std::string Order(const FrameReading &reading) {
		std::string order;
		for (const FrameSpan &span : reading.Spans)
			order.append(std::string(span.Depth, '.')).append(span.Name).append(" ");
		return order;
	}
}

TEST_CASE("A statistic is a figure some frame really had", "[core][framewindow]") {
	const std::array<double, 10> ten{4, 10, 1, 9, 2, 8, 3, 7, 5, 6};
	CHECK(PickReading(ten, FrameStatistic::Raw) == 4);
	CHECK(PickReading(ten, FrameStatistic::Median) == 5);
	CHECK(PickReading(ten, FrameStatistic::Ninetieth) == 9);
	CHECK(PickReading(ten, FrameStatistic::Maximum) == 10);

	const std::array<double, 1> one{3};
	const std::array<double, 2> two{8, 2};
	for (const FrameStatistic statistic : STATISTICS) {
		CHECK(PickReading({}, statistic) == 0);
		CHECK(PickReading(one, statistic) == 3);
	}
	CHECK(PickReading(two, FrameStatistic::Median) == 2);
	CHECK(PickReading(two, FrameStatistic::Ninetieth) == 8);

	CHECK(StepFrameStatistic(FrameStatistic::Raw, 1) == FrameStatistic::Median);
	CHECK(StepFrameStatistic(FrameStatistic::Raw, -1) == FrameStatistic::Maximum);
	CHECK(StepFrameStatistic(FrameStatistic::Maximum, 1) == FrameStatistic::Raw);
	CHECK(GetFrameStatisticName(FrameStatistic::Raw) == "raw");
	CHECK(GetFrameStatisticName(FrameStatistic::Median) == "q50");
	CHECK(GetFrameStatisticName(FrameStatistic::Ninetieth) == "q90");
	CHECK(GetFrameStatisticName(FrameStatistic::Maximum) == "max");
	CHECK(GetFrameStatisticName(FrameStatistic::Count) == "?");
}

TEST_CASE("The window reads each figure of the last ten frames on its own", "[core][framewindow]") {
	FrameWindow window;
	CHECK(window.Read(FrameStatistic::Maximum).Spans.empty());

	// Frame n of 0 to 11 works n ms and waits 11 - n. The first two fall out.
	for (int frame = 0; frame < 12; frame++) {
		const auto work = static_cast<float>(frame);
		const float wait = 11.0f - work;
		// Text that dies with the turn, as a frame's copied names do.
		const std::string name = "work";
		window.Add(Frame({Span(name, ROOT, 0, 11.0f, work, wait)}, 11.0f, wait));
	}
	REQUIRE(window.Frames() == FRAME_WINDOW_FRAMES);

	const auto check = [&](FrameStatistic statistic, float busy, float idle) {
		const FrameReading reading = window.Read(statistic);
		INFO(GetFrameStatisticName(statistic));
		REQUIRE(reading.Spans.size() == 1);
		const FrameSpan &span = reading.Spans.front();
		CHECK(span.Name == "work");
		CHECK(span.Milliseconds - span.IdleMilliseconds == Approx(busy));
		CHECK(span.IdleMilliseconds == Approx(idle));
		CHECK(span.SelfMilliseconds == Approx(busy));
		CHECK(reading.FrameMilliseconds == Approx(11.0f));
		CHECK(reading.BusyMilliseconds == Approx(busy));
		CHECK(reading.IdleMilliseconds == Approx(idle));
		CHECK(reading.Categories[static_cast<size_t>(ProfileCategory::Engine)] == Approx(busy));
	};
	check(FrameStatistic::Raw, 11.0f, 0.0f);
	check(FrameStatistic::Median, 6.0f, 4.0f);
	check(FrameStatistic::Ninetieth, 10.0f, 8.0f);
	check(FrameStatistic::Maximum, 11.0f, 9.0f);
	CHECK(window.Read(FrameStatistic::Raw).Frames == 1);
	CHECK(window.Read(FrameStatistic::Median).Frames == 10);

	// A copy stands on its own.
	const FrameWindow copy = window;
	window.Clear();
	CHECK(window.Read(FrameStatistic::Raw).Spans.empty());
	CHECK(copy.Read(FrameStatistic::Raw).Spans.front().Name == "work");
}

TEST_CASE("Spans of different frames meet by their place in the tree", "[core][framewindow]") {
	FrameWindow window;
	// An old frame with a spike between two siblings, and a world more.
	window.Add(Frame(
		{
			Span("tick", ROOT, 0, 20, 1),
			Span("world", 0, 1, 2, 2),
			Span("spike", 0, 1, 14, 4),
			Span("inside", 2, 2, 10, 10),
			Span("world", 0, 1, 3, 3),
			Span("draw", ROOT, 0, 1, 1),
		},
		21
	));
	for (int frame = 0; frame < 9; frame++)
		window.Add(Frame(
			{
				Span("tick", ROOT, 0, 6, 1),
				Span("world", 0, 1, 1, 1),
				Span("world", 0, 1, 4, 4),
				Span("draw", ROOT, 0, 2, 1),
				// The name of a root, elsewhere: another span.
				Span("tick", 3, 1, 1, 1),
			},
			8
		));

	const FrameReading raw = window.Read(FrameStatistic::Raw);
	CHECK(Order(raw) == "tick .world .world draw .tick ");
	const FrameReading worst = window.Read(FrameStatistic::Maximum);
	CHECK(Order(worst) == "tick .world .spike ..inside .world draw .tick ");
	CHECK(Find(worst, "tick")->Milliseconds == 20);
	CHECK(Find(worst, "tick", 1)->Milliseconds == 1);
	CHECK(Find(worst, "world")->Milliseconds == 2);
	CHECK(Find(worst, "world", 1)->Milliseconds == 4);
	CHECK(Find(worst, "inside")->Milliseconds == 10);
	CHECK(worst.Spans[Find(worst, "inside")->Parent].Name == "spike");
	CHECK(worst.Spans[Find(worst, "spike")->Parent].Name == "tick");
	// One frame in ten is not nine in ten.
	CHECK(Find(window.Read(FrameStatistic::Ninetieth), "spike") == nullptr);
	CHECK(Find(window.Read(FrameStatistic::Median), "tick")->Milliseconds == 6);
	for (const FrameStatistic statistic : STATISTICS) {
		const FrameReading reading = window.Read(statistic);
		for (size_t index = 0; index < reading.Spans.size(); index++) {
			const FrameSpan &span = reading.Spans[index];
			if (span.Depth == 0) {
				CHECK(span.Parent == ROOT);
			} else {
				REQUIRE(span.Parent < index);
				CHECK(reading.Spans[span.Parent].Depth + 1 == span.Depth);
			}
			CHECK(span.StartMilliseconds + span.Milliseconds <= reading.FrameMilliseconds + 0.001f);
		}
	}
}

TEST_CASE("A span starts inside its parent in every statistic", "[core][framewindow]") {
	FrameWindow window;
	const auto at = [](FrameSpan span, float start, float lost = 0.0f) {
		span.StartMilliseconds = start;
		span.DroppedMilliseconds = lost;
		return span;
	};
	// The work before `render` takes another time in every frame, so a child's own
	// start in the newest frame says nothing about where its parent is put.
	for (int frame = 0; frame < 10; frame++) {
		const float before = static_cast<float>((frame * 7) % 10);
		std::vector<FrameSpan> spans{
			at(Span("tick", ROOT, 0, before + 6, 1), 0),
			at(Span("simulate", 0, 1, before, before), 0.5f),
			at(Span("render", 0, 1, 5, 1), before + 0.5f, 0.5f),
			at(Span("cull", 2, 2, 1, 1), before + 1.0f),
			at(Span("draw", 2, 2, 3, 3), before + 2.0f),
		};
		AnalysedFrame analysed = Frame(spans, before + 6);
		analysed.Dropped = 5;
		analysed.OffThreadDropped = 3;
		window.Add(analysed);
	}
	for (const FrameStatistic statistic : STATISTICS) {
		const FrameReading reading = window.Read(statistic);
		INFO(GetFrameStatisticName(statistic));
		CHECK(Order(reading) == "tick .simulate .render ..cull ..draw ");
		for (const FrameSpan &span : reading.Spans) {
			if (span.Parent == ROOT) continue;
			const FrameSpan &parent = reading.Spans[span.Parent];
			INFO(span.Name);
			CHECK(span.StartMilliseconds >= parent.StartMilliseconds - 0.001f);
			CHECK(
				span.StartMilliseconds + span.Milliseconds <=
				parent.StartMilliseconds + parent.Milliseconds + 0.001f
			);
		}
		const FrameSpan &render = *Find(reading, "render");
		CHECK(Find(reading, "cull")->StartMilliseconds - render.StartMilliseconds == Approx(0.5f));
		CHECK(Find(reading, "draw")->StartMilliseconds - render.StartMilliseconds == Approx(1.5f));
		CHECK(render.DroppedMilliseconds == 0.5f);
		CHECK(reading.OffThreadDropped == 3 * reading.Frames);
		CHECK(reading.Dropped == 5 * reading.Frames);
	}
}

TEST_CASE("Passes that drew nothing join the next drawn frame", "[core][framewindow]") {
	FrameWindow window;
	const std::array glyphs{FrameCount{"glyphs", ProfileCategory::Interface, 3}};
	for (int frame = 0; frame < 10; frame++) {
		for (int pass = 0; pass < 4; pass++) {
			const std::vector<FrameSpan> spans{Span("poll", ROOT, 0, 1, 0), Span("wait", 0, 1, 1, 1, 1)};
			window.Add(
				{.Spans = spans, .Counts = glyphs, .Milliseconds = 1, .IdleMilliseconds = 1, .Drew = false}
			);
			CHECK(window.Frames() == static_cast<size_t>(frame));
		}
		const std::vector<FrameSpan> drawn{
			Span("poll", ROOT, 0, 1, 1), Span("tick", ROOT, 0, 2, 2), Span("draw", ROOT, 0, 3, 3)
		};
		window.Add(Frame(drawn, 6));
	}
	for (const FrameStatistic statistic : STATISTICS) {
		const FrameReading reading = window.Read(statistic);
		INFO(GetFrameStatisticName(statistic));
		CHECK(Order(reading) == "poll .wait tick draw ");
		CHECK(reading.FrameMilliseconds == 10);
		CHECK(reading.IdleMilliseconds == 4);
		CHECK(Find(reading, "poll")->SelfMilliseconds == 1);
		CHECK(Find(reading, "wait")->IdleMilliseconds == 4);
		CHECK(reading.Counts.front().Value == 12);
	}
	// What waits for a drawn frame goes with the rest.
	window.Add({.Spans = {}, .Counts = {}, .Milliseconds = 5, .Drew = false});
	window.Clear();
	window.Add(Frame({Span("draw", ROOT, 0, 1, 1)}, 1));
	CHECK(window.Read(FrameStatistic::Raw).FrameMilliseconds == 1);
}

TEST_CASE("Rows and heap samples are read the same way", "[core][framewindow]") {
	FrameRowWindow rows;
	HeapWindow heap;
	for (int frame = 1; frame <= 11; frame++) {
		std::vector<FrameRow> frameRows{
			{.Name = "move", .Value = static_cast<double>(frame), .IsTime = true},
			// The same system in a second world is another row.
			{.Name = "move", .Value = 100.0, .IsTime = true},
		};
		if (frame == 5) frameRows.push_back({.Name = "once", .Value = 7.0});
		rows.Add(std::move(frameRows));

		HeapFigures figures;
		figures.Totals.LiveBytes = frame * 1000;
		figures.Gpu.LiveBytes = static_cast<uint64_t>(20 - frame);
		figures.Rows.push_back({.Node = 3, .Name = "world", .Depth = 1, .InclusiveBytes = frame * 10});
		if (frame == 11) figures.Rows.push_back({.Node = 4, .Name = "new", .Depth = 1, .InclusiveBytes = 5});
		heap.Add(std::move(figures));
	}

	const std::vector<FrameRow> worst = rows.Read(FrameStatistic::Maximum);
	REQUIRE(worst.size() == 3);
	CHECK(worst[0].Value == 11);
	CHECK(worst[1].Value == 100);
	CHECK(worst[2].Name == "once");
	const std::vector<FrameRow> middle = rows.Read(FrameStatistic::Median);
	REQUIRE(middle.size() == 2);
	CHECK(middle[0].Value == 6);
	CHECK(rows.Read(FrameStatistic::Raw).size() == 2);

	CHECK(heap.Samples() == 10);
	const HeapFigures sampled = heap.Read(FrameStatistic::Median);
	CHECK(sampled.Totals.LiveBytes == 6000);
	CHECK(sampled.Gpu.LiveBytes == 13);
	REQUIRE(sampled.Rows.size() == 2);
	CHECK(sampled.Rows[0].InclusiveBytes == 60);
	// It was there in one of ten samples.
	CHECK(sampled.Rows[1].InclusiveBytes == 0);
	CHECK(heap.Read(FrameStatistic::Raw).Totals.LiveBytes == 11000);
}

TEST_CASE("Counters nobody drains are read as what they grew by", "[core][framewindow]") {
	const Name draws("test.framewindow.draws");
	const Name late("test.framewindow.late");
	const Name spent("test.framewindow.spent");
	FrameRowWindow rows;
	std::vector<Counter> totals{{draws, 500, 50, false}};
	rows.AddTotals(totals);
	CHECK(rows.Read(FrameStatistic::Raw).empty());

	totals = {{draws, 530, 52, false}, {spent, 4'000'000, 1, true}};
	rows.AddTotals(totals);
	std::vector<FrameRow> raw = rows.Read(FrameStatistic::Raw);
	REQUIRE(raw.size() == 2);
	CHECK(raw[0].Value == 30);
	CHECK(raw[0].Samples == 2);
	CHECK(raw[1].IsTime);
	CHECK(raw[1].Value == 4);

	// Unchanged ones have no row, and a sink emptied in between starts over.
	totals = {{draws, 7, 1, false}, {late, 3, 1, false}, {spent, 4'000'000, 1, true}};
	rows.AddTotals(totals);
	raw = rows.Read(FrameStatistic::Raw);
	REQUIRE(raw.size() == 2);
	CHECK(raw[0].Value == 7);
	CHECK(raw[1].Name == "test.framewindow.late");
	CHECK(rows.Read(FrameStatistic::Maximum).front().Value == 30);
}

TEST_CASE("A row window that reuses its frames reads what a new one does", "[core][framewindow]") {
	FrameRowWindow kept;
	std::vector<std::vector<FrameRow>> frames;
	for (int frame = 0; frame < 25; frame++) {
		// Longer and shorter frames in turn, with names that come and go.
		std::vector<FrameRow> rows;
		for (int row = 0; row < 3 + frame * 7 % 11; row++)
			rows.push_back({
				.Name = "a system with a long name " + std::to_string((frame + row) % 13),
				.Value = static_cast<double>(frame * row),
				.Samples = static_cast<uint32_t>(row + 1),
				.IsTime = row % 2 == 0,
			});
		if (frame % 2 == 0) {
			kept.Add(rows);
		} else {
			kept.Begin();
			for (const FrameRow &row : rows)
				kept.Put(row.Name, row.Value, row.Samples, row.IsTime);
		}
		frames.push_back(std::move(rows));

		FrameRowWindow fresh;
		const size_t oldest = frames.size() - std::min(frames.size(), FRAME_WINDOW_FRAMES);
		for (size_t at = oldest; at < frames.size(); at++)
			fresh.Add(frames[at]);
		for (const FrameStatistic statistic : STATISTICS) {
			const std::vector<FrameRow> one = kept.Read(statistic), other = fresh.Read(statistic);
			REQUIRE(one.size() == other.size());
			for (size_t at = 0; at < one.size(); at++) {
				CHECK(one[at].Name == other[at].Name);
				CHECK(one[at].Value == other[at].Value);
				CHECK(one[at].Samples == other[at].Samples);
				CHECK(one[at].IsTime == other[at].IsTime);
			}
		}
	}
	const std::vector<FrameRow> newest = kept.Read(FrameStatistic::Raw);
	REQUIRE(newest.size() == frames.back().size());
	CHECK(newest.back().Name == frames.back().back().Name);
	kept.Clear();
	CHECK(kept.Read(FrameStatistic::Maximum).empty());
}

TEST_CASE("The graph keeps whole frames only while it is asked to", "[core][framewindow]") {
	const auto collect = [](int frames) {
		for (int frame = 0; frame < frames; frame++) {
			FrameGraph::BeginFrame();
			{
				const std::string name = "frame " + std::to_string(frame % 2);
				FrameGraph::CopiedScope outer("outer", name, ProfileCategory::Script);
				FrameGraph::Report("reported", ProfileCategory::Physics, static_cast<float>(frame + 1));
			}
			FrameGraph::EndFrame();
		}
	};
	for (const bool background : {false, true}) {
		INFO("background " << background);
		FrameGraph::SetEnabled(true);
		FrameGraph::SetBackgroundAnalysis(background);
		collect(2);
		CHECK(FrameGraph::CopyRecent().Frames() == 0);

		FrameGraph::SetRecentKept(true);
		for (int frame = 0; frame < 3; frame++) {
			collect(2);
			FrameGraph::Flush();
		}
		CHECK(FrameGraph::CopyRecent().Frames() == 6);
		const FrameReading raw = FrameGraph::ReadRecent(FrameStatistic::Raw);
		CHECK(Order(raw) == "frame 1 .reported ");
		CHECK(raw.FrameMilliseconds == FrameGraph::FrameMilliseconds());
		CHECK(
			raw.Categories[static_cast<size_t>(ProfileCategory::Physics)] ==
			FrameGraph::CategoryMilliseconds(ProfileCategory::Physics)
		);
		CHECK(
			Order(FrameGraph::ReadRecent(FrameStatistic::Maximum)) == "frame 0 .reported frame 1 .reported "
		);

		FrameGraph::SetRecentKept(false);
		CHECK(FrameGraph::CopyRecent().Frames() == 0);
		FrameGraph::SetBackgroundAnalysis(false);
		FrameGraph::SetEnabled(false);
	}
}

TEST_CASE("The report has a section for every statistic", "[core][framewindow]") {
	FrameWindow frames;
	FrameWindow device;
	FrameRowWindow systems;
	FrameRowWindow counters;
	HeapWindow heap;
	for (int frame = 1; frame <= 10; frame++) {
		const auto cost = static_cast<float>(frame);
		const std::vector<FrameSpan> spans{
			Span("tick", ROOT, 0, cost, 0),
			Span("a|b\n`c", 0, 1, cost, cost),
		};
		const std::array counts{FrameCount{"glyphs", ProfileCategory::Interface, 40.0 + frame}};
		frames.Add({.Spans = spans, .Counts = counts, .Milliseconds = cost});
		device.Add(Frame({Span("pass", ROOT, 0, cost / 2, cost / 2)}, cost / 2));
		systems.Add({{.Name = "move|all", .Value = cost / 4, .IsTime = true}});
		counters.Add(std::vector<FrameRow>{});
		HeapFigures figures;
		figures.Totals.LiveBytes = int64_t{frame} << 20;
		figures.Rows.push_back({.Node = 1, .Name = "world", .Depth = 1, .InclusiveBytes = 2048});
		heap.Add(std::move(figures));
	}
	FrameReport report{
		.Program = "client",
		.Frames = &frames,
		.Gpu = &device,
		.Systems = &systems,
		.Counters = &counters,
		.Heap = &heap,
	};

	DeltaSample deltas;
	deltas.ClosedFrames = 60;
	deltas.Sources = {
		{.Name = "render.rows", .Shown = {}, .Total = {60, 60, 0}, .ActiveFrames = 60, .HasRows = true},
	};
	report.Deltas = &deltas;

	const std::filesystem::path folder =
		std::filesystem::temp_directory_path() / "engine-core-framewindow-test" / "made";
	std::filesystem::remove_all(folder.parent_path());
	const auto now = std::chrono::system_clock::now();
	const std::filesystem::path path = NextFrameReportPath(folder, "client", now);
	CHECK(path.extension() == ".md");
	std::string failure;
	REQUIRE(WriteFrameReport(path, report, failure));
	CHECK(NextFrameReportPath(folder, "client", now) != path);
	// A folder in the file's place cannot be written.
	CHECK_FALSE(WriteFrameReport(folder, report, failure));
	CHECK_FALSE(failure.empty());

	// The same sample as a file of its own, in the form its name asks for.
	const auto written = [&](const std::filesystem::path &file) {
		REQUIRE(WriteDeltaReport(file, deltas, "server", "tick", failure));
		std::ifstream in(file, std::ios::binary);
		return std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
	};
	CHECK(written(folder / "updates.json") == FormatDeltaJson(deltas, "tick"));
	const std::string markdown = written(folder / "deeper" / "updates.md");
	CHECK(markdown.starts_with("# server update report\n"));
	CHECK(markdown.ends_with(FormatDeltaReport(deltas, "tick")));

	std::ifstream in(path, std::ios::binary);
	const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
	in.close();
	std::filesystem::remove_all(folder.parent_path());
	CHECK(text == FormatFrameReport(report));

	// Every section in order, each with every part and its own figures.
	size_t from = 0;
	const std::array totals{"10.000 ms", "5.000 ms", "9.000 ms", "10.000 ms"};
	const std::array live{"10.00 MiB", "5.00 MiB", "9.00 MiB", "10.00 MiB"};
	for (size_t index = 0; index < STATISTICS.size(); index++) {
		const std::string heading = "\n## " + std::string(GetFrameStatisticName(STATISTICS[index])) + "\n";
		INFO(heading);
		const size_t at = text.find(heading, from);
		REQUIRE(at != std::string::npos);
		const size_t end = text.find("\n## ", at + heading.size());
		const std::string section = text.substr(at, end - at);
		from = at + 1;
		for (const char *part :
			 {"### Spans",
			  "### Categories",
			  "### Counts",
			  "### GPU spans",
			  "### Systems",
			  "### Counters",
			  "### Heap",
			  "  a|b  c\n",
			  "move\\|all",
			  "None were recorded.",
			  "world"})
			CHECK(section.find(part) != std::string::npos);
		CHECK(section.find(totals[index]) != std::string::npos);
		CHECK(section.find(live[index]) != std::string::npos);
	}
	// What was updated is there once, after the statistics.
	const size_t updates = text.find("\n## Updates\n");
	REQUIRE(updates != std::string::npos);
	CHECK(updates > text.find("\n## max\n"));
	CHECK(text.find("render.rows") > updates);
	CHECK(text.find("unchanged ", updates) != std::string::npos);
	CHECK(text.find("\n## Updates\n", updates + 1) == std::string::npos);

	const std::string bare = FormatFrameReport({.Program = "server", .Unit = "tick", .Frames = &frames});
	CHECK(bare.find("### Heap") == std::string::npos);
	CHECK(bare.find("## Updates") == std::string::npos);
}
