#include "Recorder.hpp"

#include <engine/core/CoreWait.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.dashboard.recorder")

using Catch::Approx;
using engine::core::AnalysedFrame;
using engine::core::FrameSpan;
using engine::core::ProfileCategory;
using engine::dashboard::Lane;
using engine::dashboard::MergedNode;
using engine::dashboard::MergedTree;
using engine::dashboard::RecordedSpan;
using engine::dashboard::Recorder;

namespace {
	FrameSpan Span(
		std::string_view name,
		uint32_t depth,
		uint32_t parent,
		float start,
		float milliseconds,
		float self,
		ProfileCategory category = ProfileCategory::Engine
	) {
		FrameSpan span;
		span.Name = name;
		span.Depth = depth;
		span.Parent = parent;
		span.StartMilliseconds = start;
		span.Milliseconds = milliseconds;
		span.SelfMilliseconds = self;
		span.Category = category;
		return span;
	}

	// A frame with one system in it, `milliseconds` long, and what `also` holds.
	void
	Add(Recorder &recorder,
		double seconds,
		float milliseconds,
		bool drew = true,
		std::vector<FrameSpan> also = {},
		float idle = 0.0f) {
		std::vector<FrameSpan> spans{
			Span("update", 0, 0, 0.0f, milliseconds, milliseconds - 1.0f),
			Span("physics", 1, 0, 0.5f, 1.0f, 1.0f, ProfileCategory::Physics),
		};
		spans.insert(spans.end(), also.begin(), also.end());
		AnalysedFrame frame;
		frame.Seconds = seconds;
		frame.Milliseconds = milliseconds;
		frame.IdleMilliseconds = idle;
		frame.Drew = drew;
		frame.Spans = spans;
		recorder.Add(frame);
	}

	const MergedNode *Find(const MergedTree &tree, const Recorder &recorder, std::string_view name) {
		const auto sites = recorder.Sites();
		for (const MergedNode &node : tree.Nodes)
			if (sites[node.Site].Name == name) return &node;
		return nullptr;
	}
}

TEST_CASE("a pass that drew nothing is part of the next frame that did", "[dashboard]") {
	Recorder recorder;
	Add(recorder, 1.0, 4.0f, false);
	CHECK(recorder.Newest(10).empty());
	Add(recorder, 1.1, 6.0f);

	const auto newest = recorder.Newest(10);
	REQUIRE(newest.size() == 1);
	CHECK(newest[0].Milliseconds == Approx(10.0f));
	const auto frame = recorder.Find(newest[0].Id);
	REQUIRE(frame != nullptr);
	REQUIRE(frame->Spans.size() == 4);
	// The second pass stands behind the first one, and its tree is its own.
	CHECK(frame->Spans[0].Parent == RecordedSpan::NO_PARENT);
	CHECK(frame->Spans[2].Parent == RecordedSpan::NO_PARENT);
	CHECK(frame->Spans[3].Parent == 2);
	CHECK(frame->Spans[2].Start == Approx(4.0f));
	CHECK(frame->Spans[3].Start == Approx(4.5f));
}

TEST_CASE("frames are added up by path, over the part that was asked for", "[dashboard]") {
	Recorder recorder;
	for (int index = 0; index < 20; index++)
		Add(recorder, static_cast<double>(index), 5.0f);

	const MergedTree all = recorder.Merge(600.0, 19.0);
	CHECK(all.Frames == 20);
	CHECK(all.FrameMilliseconds == Approx(100.0));
	const MergedNode *update = Find(all, recorder, "update");
	const MergedNode *physics = Find(all, recorder, "physics");
	REQUIRE(update != nullptr);
	REQUIRE(physics != nullptr);
	CHECK(update->Calls == 20);
	CHECK(update->Total == Approx(100.0));
	CHECK(update->Self == Approx(80.0));
	CHECK(physics->Total == Approx(20.0));
	CHECK(&all.Nodes[physics->Parent] == update);

	// Five seconds are kept together, so a short look back takes the last one or two of them.
	const MergedTree recent = recorder.Merge(1.0, 19.0);
	CHECK(recent.Frames < 11);
	CHECK(recent.Frames >= 1);
	CHECK(recent.Seconds < 10.0);

	recorder.Clear();
	CHECK(recorder.Merge(600.0, 19.0).Frames == 0);
	CHECK(recorder.Newest(10).empty());
	CHECK(recorder.Worst().empty());
}

TEST_CASE("the slowest frames stay, slowest first, and go when they are old", "[dashboard]") {
	Recorder recorder;
	for (int index = 0; index < 100; index++)
		Add(recorder, index * 0.01, static_cast<float>(5 + (index * 37) % 100));

	auto worst = recorder.Worst();
	REQUIRE(worst.size() == Recorder::MAXIMUM_WORST);
	for (size_t index = 0; index < worst.size(); index++)
		CHECK(worst[index]->Milliseconds == Approx(static_cast<float>(104 - index)));

	Add(recorder, Recorder::KEPT_SECONDS + 10.0, 2.0f);
	worst = recorder.Worst();
	REQUIRE(worst.size() == 1);
	CHECK(worst[0]->Milliseconds == Approx(2.0f));
}

TEST_CASE("the card's newest frame goes with a frame, and busy time counts overlap once", "[dashboard]") {
	Recorder recorder;
	Add(recorder, 1.0, 5.0f);
	const std::vector<FrameSpan> passes{
		Span("shadows", 0, 0, 0.0f, 3.0f, 3.0f, ProfileCategory::Gpu),
		// Runs beside the first one for two milliseconds.
		Span("async", 0, 0, 1.0f, 4.0f, 4.0f, ProfileCategory::Gpu),
	};
	recorder.AddGpu(passes);
	Add(recorder, 1.1, 5.0f);
	Add(recorder, 1.2, 5.0f);

	const auto figures = recorder.Newest(3);
	REQUIRE(figures.size() == 3);
	CHECK(figures[0].Gpu < 0.0f);
	CHECK(figures[1].Gpu == Approx(5.0f));
	CHECK(figures[2].Gpu < 0.0f);
	// Both later frames show it, and only the first of them says that it is new.
	const auto second = recorder.Find(figures[1].Id);
	const auto third = recorder.Find(figures[2].Id);
	REQUIRE(second->Gpu != nullptr);
	CHECK(second->Gpu == third->Gpu);
	CHECK(second->GpuIsNew);
	CHECK_FALSE(third->GpuIsNew);

	const MergedTree tree = recorder.Merge(600.0, 2.0);
	const MergedNode *shadows = Find(tree, recorder, "shadows");
	REQUIRE(shadows != nullptr);
	CHECK(shadows->Whose == Lane::Gpu);
	CHECK(tree.GpuFrames == 1);
}

TEST_CASE("an interval has the shape of its frames and starts again when taken", "[dashboard]") {
	Recorder recorder;
	for (int index = 1; index <= 100; index++) {
		const FrameSpan wait =
			Span(engine::core::CORE_WAIT_SPAN, 1, 0, 0.0f, 0.5f, 0.5f, ProfileCategory::Idle);
		Add(recorder, index * 0.01, static_cast<float>(index), true, {wait}, 1.0f);
	}
	const auto interval = recorder.TakeInterval();
	CHECK(interval.Frames == 100);
	CHECK(interval.Median == Approx(51.0f));
	CHECK(interval.NinetyFifth == Approx(96.0f));
	CHECK(interval.Longest == Approx(100.0f));
	CHECK(interval.Busy == Approx(49.5f));
	CHECK(interval.CoreWait == Approx(0.5f));
	CHECK(recorder.TakeInterval().Frames == 0);
}

TEST_CASE("names without end fill the table once and then share one row", "[dashboard]") {
	Recorder recorder;
	std::vector<std::string> names;
	for (size_t index = 0; index < Recorder::MAXIMUM_SITES + 100; index++)
		names.push_back("name " + std::to_string(index));
	std::vector<FrameSpan> spans;
	for (const std::string &name : names)
		spans.push_back(Span(name, 0, 0, 0.0f, 0.001f, 0.001f));
	AnalysedFrame frame;
	frame.Drew = true;
	frame.Milliseconds = 1.0f;
	frame.Spans = spans;
	recorder.Add(frame);

	CHECK(recorder.Sites().size() == Recorder::MAXIMUM_SITES);
	const MergedTree tree = recorder.Merge(600.0, 0.0);
	uint64_t calls = 0;
	for (const MergedNode &node : tree.Nodes)
		calls += node.Calls;
	CHECK(calls == names.size());
}
