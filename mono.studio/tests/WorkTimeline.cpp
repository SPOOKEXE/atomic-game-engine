// What the Content Processing panel says about a moment, without the panel.

#include "WorkTimeline.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <numeric>
#include <string>

TEST_SUITE_ID("studio.work_timeline")
TEST_DEPENDS("engine.assets.work_log")

using Catch::Approx;
using engine::assets::WorkPage;
using engine::assets::WorkSample;
using engine::assets::WorkSpan;
using engine::assets::WorkStage;
using studio::AxisEndingAt;
using studio::MomentAt;
using studio::SeriesOf;
using studio::WorkAxis;
using studio::WorkHistory;
using studio::WorkMoment;
using studio::WorkPin;
using studio::WorkRow;

namespace {
	constexpr uint64_t SECOND = 1'000'000'000;

	// A source that counts its own sequence, as a log does.
	struct Source {
		uint64_t Run = 7;
		uint64_t Last = 0;
		WorkPage Page;

		explicit Source(uint64_t run = 7) : Run(run) {}

		Source &
		Piece(std::string asset, WorkStage stage, double from, double to, double cpu, double gpu = 0.0) {
			WorkSample piece;
			piece.Sequence = ++Last;
			piece.Asset = std::move(asset);
			piece.Stage = stage;
			piece.StartNanoseconds = static_cast<uint64_t>(from * SECOND);
			piece.EndNanoseconds = static_cast<uint64_t>(to * SECOND);
			piece.CpuNanoseconds = static_cast<uint64_t>(cpu * SECOND);
			piece.GpuNanoseconds = static_cast<uint64_t>(gpu * SECOND);
			Page.Samples.push_back(piece);
			return *this;
		}
		Source &Memory(double at, uint64_t bytes) {
			Page.Memory.push_back({++Last, static_cast<uint64_t>(at * SECOND), bytes});
			return *this;
		}
		Source &Running(std::string asset, WorkStage stage, double from) {
			Page.Open.push_back({std::move(asset), stage, static_cast<uint64_t>(from * SECOND)});
			return *this;
		}
		// Hands over what it gathered and starts the next page.
		WorkPage At(double now, uint64_t completeFrom = 0) {
			WorkPage page = std::move(Page);
			Page = {};
			page.Run = Run;
			page.Next = Last;
			page.NowNanoseconds = static_cast<uint64_t>(now * SECOND);
			page.CompleteFrom = completeFrom;
			return page;
		}
	};
}

TEST_CASE("a column keeps its edges while the graph moves on", "[studio][work]") {
	const WorkAxis early = AxisEndingAt(100 * SECOND + 7, SECOND / 2, 60);
	CHECK(early.End() == 100 * SECOND);
	CHECK(early.Begin() == 70 * SECOND);
	CHECK(early.SpanOf(0).From == 70 * SECOND);
	CHECK(early.SpanOf(59).To == 100 * SECOND);
	// The half second in progress is not shown.
	CHECK(AxisEndingAt(100 * SECOND + 499'999'999, SECOND / 2, 60).End() == 100 * SECOND);
	CHECK(AxisEndingAt(100 * SECOND + 500'000'000, SECOND / 2, 60).End() == 100 * SECOND + SECOND / 2);

	const WorkSpan held = early.SpanOf(20);
	const WorkAxis later = AxisEndingAt(105 * SECOND, SECOND / 2, 60);
	CHECK(later.PlaceOf(held.From) == Approx(10.0));
	CHECK(later.SpanOf(10).From == held.From);
	CHECK(later.SpanOf(10).To == held.To);
	CHECK(AxisEndingAt(200 * SECOND, SECOND / 2, 60).PlaceOf(held.From) < 0.0);

	// The pointer, at both edges and past them.
	CHECK(early.ColumnAt(0.0f, 600.0f) == 0);
	CHECK(early.ColumnAt(599.99f, 600.0f) == 59);
	CHECK(early.ColumnAt(305.0f, 600.0f) == 30);
	CHECK_FALSE(early.ColumnAt(600.0f, 600.0f).has_value());
	CHECK_FALSE(early.ColumnAt(-0.01f, 600.0f).has_value());
	CHECK_FALSE(early.ColumnAt(std::numeric_limits<float>::quiet_NaN(), 600.0f).has_value());
	CHECK_FALSE(early.ColumnAt(0.0f, 0.0f).has_value());

	// A clock younger than the graph is wide.
	const WorkAxis young = AxisEndingAt(3 * SECOND, SECOND, 60);
	CHECK(young.First == 0);
	CHECK(young.PlaceOf(3 * SECOND) == Approx(3.0));
	CHECK(AxisEndingAt(0, 0, 4).Width == 1);
}

TEST_CASE("the lines are rates and add up to the breakdowns", "[studio][work]") {
	WorkHistory history;
	CHECK(SeriesOf(history, AxisEndingAt(10 * SECOND, SECOND, 10)).CoresPeak == 0.0f);

	Source source;
	source.Piece("wide.png", WorkStage::Encode, 2.0, 6.0, 8.0)
		.Piece("before.png", WorkStage::Decode, -0.0, 1.5, 0.5)
		.Piece("instant", WorkStage::Check, 4.0, 4.0, 0.25)
		.Memory(3.25, 1000)
		.Memory(3.5, 3000);
	CHECK_FALSE(history.Take(source.At(10.0)));
	const WorkAxis axis = AxisEndingAt(10 * SECOND, SECOND, 9);
	studio::WorkSeries series = SeriesOf(history, axis);
	REQUIRE(series.Cores.size() == 9);
	// The view starts at one second. Eight seconds of work over four is two cores.
	CHECK(series.Cores[0] == Approx(0.5 / 3.0));
	CHECK(series.Cores[1] == Approx(2.0));
	CHECK(series.Cores[3] == Approx(2.25));
	CHECK(series.Cores[5] == 0.0f);
	CHECK(series.CoresPeak == Approx(2.25));
	CHECK_FALSE(series.GpuTimed);

	// Memory is what was last read, for as long as a reading speaks for.
	CHECK(series.Memory[1] < 0.0);
	CHECK(series.Memory[2] == 3000.0);
	CHECK(series.Memory[3] < 0.0);
	CHECK(series.MemoryLow == 3000.0);

	// Every column agrees with its own breakdown.
	for (size_t column = 0; column < axis.Columns; column++)
		CHECK(
			MomentAt(history, axis.SpanOf(column)).Cost.Total.CpuNanoseconds ==
			Approx(static_cast<double>(series.Cores[column]) * SECOND).margin(1.0)
		);

	source.Piece("graph", WorkStage::GpuGraph, 7.0, 8.0, 0.0, 0.010);
	history.Take(source.At(10.0));
	series = SeriesOf(history, axis);
	CHECK(series.GpuTimed);
	CHECK(series.Gpu[6] == Approx(10.0));
	CHECK(series.GpuPeak == Approx(10.0));
}

TEST_CASE("a history joins pages, starts over with a new run and stays bounded", "[studio][work]") {
	WorkHistory history;
	Source source;
	source.Piece("a", WorkStage::Load, 1, 2, 1);
	WorkPage first = source.At(3, 500);
	first.More = true;
	CHECK(history.Take(std::move(first)));
	CHECK(history.CompleteFrom == 500);
	const uint64_t revision = history.Revision;
	source.Running("b", WorkStage::Compress, 3);
	CHECK_FALSE(history.Take(source.At(4)));
	CHECK(history.Revision == revision);
	CHECK(history.Open.size() == 1);
	CHECK(history.CompleteFrom == 500);
	source.Piece("b", WorkStage::Compress, 3, 5, 1);
	history.Take(source.At(5));
	CHECK(history.Pieces.size() == 2);
	CHECK(history.Open.empty());
	CHECK(history.Cursor == 2);

	// The origin restarted. What it answered to the old cursor is not trusted to
	// be whole, so it is asked again from the start.
	Source again(8);
	again.Piece("c", WorkStage::Load, 0, 1, 1);
	CHECK(history.Take(again.At(1)));
	CHECK(history.Pieces.empty());
	CHECK(history.Cursor == 0);
	CHECK(history.Now == 0);
	again.Piece("c", WorkStage::Load, 0, 1, 1);
	CHECK_FALSE(history.Take(again.At(1)));
	CHECK(history.Pieces.size() == 1);

	for (int page = 0; page < 60; page++) {
		for (int piece = 0; piece < 1000; piece++)
			again.Piece("many", WorkStage::Serve, page + 2, page + 3, 0.001);
		history.Take(again.At(page + 3));
		CHECK(history.Pieces.size() <= WorkHistory::PIECES + WorkHistory::PIECES / 4);
	}
	CHECK(history.CompleteFrom > 3 * SECOND);
	CHECK(history.Pieces.front().EndNanoseconds >= history.CompleteFrom);
}

TEST_CASE("a pinned moment stands still until a second click", "[studio][work]") {
	WorkHistory history;
	Source source;
	source.Piece("rock.png", WorkStage::Encode, 10, 14, 4)
		.Piece("rock.png", WorkStage::Decode, 10, 12, 1)
		.Piece("sky.png", WorkStage::Decode, 12, 13, 1)
		.Memory(12.5, 4096)
		.Running("city.obj", WorkStage::Levels, 11);
	history.Take(source.At(20));

	WorkPin pin;
	const WorkSpan under{12 * SECOND, 13 * SECOND};
	// Moving over the graph holds nothing, and a click beside it neither.
	CHECK_FALSE(pin.Step(history, under, false));
	CHECK_FALSE(pin.Step(history, std::nullopt, true));
	CHECK_FALSE(pin.Held.has_value());

	CHECK(pin.Step(history, under, true));
	REQUIRE(pin.Held.has_value());
	const auto same = [&pin] {
		const WorkMoment &held = *pin.Held;
		REQUIRE(held.Cost.Assets.size() == 2);
		CHECK(held.Span.From == 12 * SECOND);
		CHECK(held.Cost.Assets[0].Asset == "rock.png");
		CHECK(held.Cost.Assets[1].Asset == "sky.png");
		CHECK(held.Cost.Total.CpuNanoseconds == Approx(2.0 * SECOND));
		CHECK(held.MemoryBytes == 4096);
		REQUIRE(held.Running.size() == 1);
		CHECK(held.Running[0].Asset == "city.obj");
	};
	same();
	CHECK(pin.Held->Whole);
	CHECK(pin.EndedSince(history) == 0);

	// The mouse elsewhere, and a click outside, change nothing.
	CHECK_FALSE(pin.Step(history, WorkSpan{5 * SECOND, 6 * SECOND}, false));
	CHECK_FALSE(pin.Step(history, std::nullopt, true));
	// What was running then ends. It is told and not counted.
	source.Piece("city.obj", WorkStage::Levels, 11, 25, 14).Piece("new.png", WorkStage::Load, 24, 25, 1);
	history.Take(source.At(26));
	same();
	CHECK(pin.EndedSince(history) == 1);
	CHECK_FALSE(pin.LeftKept(history));

	// The moment leaves what is kept. The copy stays and says so.
	history.Take(source.At(27, 13 * SECOND));
	same();
	CHECK(pin.LeftKept(history));
	CHECK(pin.EndedSince(history) == 0);

	// The second click frees it, wherever on the graph, and pins nothing new.
	CHECK(pin.Step(history, WorkSpan{24 * SECOND, 25 * SECOND}, true));
	CHECK_FALSE(pin.Held.has_value());
	CHECK_FALSE(pin.LeftKept(history));
	CHECK(pin.Step(history, under, true));
	CHECK_FALSE(pin.Held->Whole);
	// It was never whole, so it cannot leave.
	CHECK_FALSE(pin.LeftKept(history));
}

TEST_CASE("rows and lane tops", "[studio][work]") {
	WorkHistory history;
	Source source;
	source.Piece("one", WorkStage::Load, 0, 1, 1)
		.Piece("two", WorkStage::Load, 0, 1, 2)
		.Piece("two", WorkStage::Encode, 0, 1, 3);
	history.Take(source.At(2));
	const WorkMoment all = MomentAt(history, {0, 2 * SECOND});
	const std::vector<WorkRow> rows = studio::RowsOf(all.Cost);
	REQUIRE(rows.size() == 4);
	CHECK(rows[0].Stage == WorkRow::ASSET);
	CHECK(all.Cost.Assets[rows[0].Asset].Asset == "two");
	CHECK(all.Cost.Assets[0].Stages[rows[1].Stage].Stage == WorkStage::Encode);
	CHECK(all.Cost.Assets[0].Stages[rows[2].Stage].Stage == WorkStage::Load);
	CHECK(rows[3].Stage == WorkRow::ASSET);

	CHECK(studio::LaneTop(0.0, 1.0) == 1.0);
	CHECK(studio::LaneTop(std::numeric_limits<double>::quiet_NaN(), 1.0) == 1.0);
	CHECK(studio::LaneTop(1.2, 1.0) == Approx(2.0));
	CHECK(studio::LaneTop(2.0, 1.0) == Approx(2.0));
	CHECK(studio::LaneTop(3.3, 1.0) == Approx(5.0));
	CHECK(studio::LaneTop(70.0, 1.0) == Approx(100.0));
	CHECK(studio::LaneTop(0.3, 0.1) == Approx(0.5));
}
