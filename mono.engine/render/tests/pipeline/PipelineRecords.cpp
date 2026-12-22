#include "pipeline/PipelineRecorder.hpp"

#include <engine/render/View.hpp>
#include <engine/render/pipeline/PipelineRecords.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <set>
#include <span>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.render.pipelinerecords")
TEST_DEPENDS("engine.core.hooks")
TEST_DEPENDS("engine.core.hookring")
TEST_TIER("fast")

using namespace engine;
using namespace engine::render;

namespace {
	View ViewOf(uint64_t world, const char *name, size_t slot) {
		View view;
		view.World = world;
		view.WorldName = core::Name(name);
		view.Slot = slot;
		return view;
	}

	std::vector<RenderStageRecord>
	At(const std::vector<RenderStageRecord> &records, RenderBoundary boundary) {
		std::vector<RenderStageRecord> found;
		std::ranges::copy_if(records, std::back_inserter(found), [&](const auto &record) {
			return record.Boundary == boundary;
		});
		return found;
	}
}

TEST_CASE("every render boundary and counter has one stable name", "[render][hooks]") {
	std::set<std::string_view> names;
	for (size_t index = 0; index < RENDER_BOUNDARY_COUNT; index++) {
		const std::string_view name = Describe(static_cast<RenderBoundary>(index));
		CHECK(name.starts_with("render."));
		CHECK(names.insert(name).second);
	}
	std::set<std::string_view> metrics;
	std::array<size_t, RENDER_BOUNDARY_COUNT> carried{};
	for (size_t index = 0; index < RENDER_COUNTER_COUNT; index++) {
		const auto counter = static_cast<RenderCounter>(index);
		INFO(Describe(counter));
		CHECK(Describe(counter).starts_with("render."));
		CHECK(metrics.insert(Describe(counter)).second);
		// A record of the counter's own boundary has a slot for it, and no other.
		RenderStageRecord record{.Boundary = BoundaryOf(counter)};
		CHECK_FALSE(record.Count(counter));
		CHECK_FALSE(CopyCounts({}, record, true));
		CHECK(record.Count(counter) == 0);
		CHECK(record.Available.Has(RenderField::Counters));
		carried[static_cast<size_t>(record.Boundary)]++;
	}
	CHECK(std::ranges::max(carried) == RENDER_COUNTERS_PER_BOUNDARY);
	CHECK(BoundaryOf(RenderCounter::WeatherFieldDispatches) == RenderBoundary::Weather);
	CHECK(IsLevel(RenderCounter::WeatherGenerations));
	CHECK_FALSE(IsLevel(RenderCounter::WeatherFieldDispatches));
}

TEST_CASE("a recorder turns one batch into frame, view, node, pass and stage records", "[render][hooks]") {
	PipelineRecorder recorder;
	const std::array views{ViewOf(1, "first", 0), ViewOf(1, "first", 1), ViewOf(2, "second", 2)};
	const core::Name pipeline("recorded"), shadow("sun-shadow"), shadowKind("shadow"), pass("depth");

	// Off: a frame opens nothing, and every boundary is a no-op.
	recorder.BeginFrame(nullptr, views);
	CHECK_FALSE(recorder.Recording());
	recorder.EndFrame({});
	recorder.AddRelease(RenderRelease::DropPortalImage, 4, true);
	CHECK(recorder.Latest() == 0);

	recorder.Ask(core::HookConsumer::Host, core::HookMask(core::HookFamily::Render));
	recorder.BeginFrame(nullptr, views);
	REQUIRE(recorder.Recording());
	std::optional<RenderRecordSource> source;
	{
		const CountScope counts(recorder.Counts());
		FrameResult result;
		Count(RenderCounter::PipelineDeferredCreates, 2);
		recorder.BeginView(views[0], pipeline, result);
		recorder.EndScenePlan(7, 3);
		recorder.BeginNode(shadow, shadowKind);
		recorder.AddNodeTime(1.0);
		recorder.BeginPass(pass);
		source = recorder.Source();
		result.DrawCalls = 5;
		result.Triangles = 50;
		Count(RenderCounter::ShadowClears, 1);
		recorder.EndPass();
		recorder.EndNode(true);
		recorder.EndView();
		recorder.BeginView(views[2], pipeline, result);
		recorder.BeginNode(core::Name("refused"), core::Name("custom"));
		result.DrawCalls = 6;
		recorder.EndNode(false);
		recorder.EndView();
	}
	const std::array levels{PipelineRecorder::WorldLevels{.World = 2, .WeatherGenerations = 3}};
	recorder.EndFrame(
		{.Outcome = RenderOutcome::Submitted, .FramesInFlight = 1, .FrameLimit = 2, .Worlds = levels}
	);
	CHECK_FALSE(recorder.Recording());

	const auto nodes = recorder.Nodes(0);
	REQUIRE(nodes.size() == 3);
	CHECK(nodes[0].Boundary == RenderBoundary::Pass);
	CHECK(nodes[0].Name == pass);
	CHECK(nodes[0].Work.DrawCalls == 5);
	CHECK(nodes[1].Boundary == RenderBoundary::Node);
	CHECK(nodes[1].Name == shadow);
	CHECK(nodes[1].Accepted);
	CHECK(nodes[1].CpuMilliseconds >= 1.0);
	CHECK_FALSE(nodes[1].Available.Has(RenderField::GpuTime));
	CHECK(nodes[2].Source.World == 2);
	CHECK(nodes[2].Source.ViewSlot == 2);
	CHECK(nodes[2].Source.Pipeline == pipeline);
	CHECK_FALSE(nodes[2].Accepted);

	const auto stages = recorder.Stages(0);
	const auto planned = At(stages, RenderBoundary::ScenePlan);
	REQUIRE(planned.size() == 1);
	CHECK(planned[0].Visible == 7);
	CHECK(planned[0].Culled == 3);
	const auto shadows = At(stages, RenderBoundary::Shadow);
	REQUIRE(shadows.size() == 1);
	CHECK(shadows[0].Count(RenderCounter::ShadowClears) == 1);
	CHECK(shadows[0].Work.DrawCalls == 5);
	CHECK(At(stages, RenderBoundary::View).size() == 2);
	// Only the frame's own world carries its levels, and a view cannot.
	const auto weather = At(stages, RenderBoundary::Weather);
	REQUIRE(weather.size() == 1);
	CHECK(weather[0].Source.World == 2);
	CHECK_FALSE(weather[0].Available.Has(RenderField::View));
	CHECK(weather[0].Count(RenderCounter::WeatherGenerations) == 3);
	const auto frames = At(stages, RenderBoundary::Frame);
	REQUIRE(frames.size() == 2);
	CHECK(frames[0].Source.WorldName == core::Name("first"));
	CHECK(frames[0].Work.DrawCalls == 5);
	CHECK(frames[0].Visible == 7);
	CHECK(frames[0].Outcome == RenderOutcome::Submitted);
	CHECK(frames[0].FramesInFlight == 1);
	CHECK(frames[0].FrameLimit == 2);
	CHECK(frames[0].Count(RenderCounter::PipelineDeferredCreates) == 2);
	CHECK(frames[1].Work.DrawCalls == 1);

	// Device time resolves later and keeps the identity of the frame it timed.
	const uint64_t before = recorder.Latest();
	REQUIRE(source);
	recorder.AddGpuPass(*source, pass, 0.25);
	const auto late = recorder.Nodes(before);
	REQUIRE(late.size() == 1);
	CHECK(late[0].Boundary == RenderBoundary::PassGpu);
	CHECK(late[0].Source.Frame == 1);
	CHECK(late[0].Source.ViewSlot == 0);
	CHECK(late[0].GpuMilliseconds == 0.25);
	CHECK(late[0].Available.Has(RenderField::GpuTime));
	CHECK_FALSE(late[0].Available.Has(RenderField::CpuTime));

	recorder.AddRelease(RenderRelease::ReplacePortalImage, 9, false);
	REQUIRE(recorder.Releases(before).size() == 1);
	CHECK(recorder.Releases(before)[0].Token == 9);
	CHECK_FALSE(recorder.Releases(before)[0].Applied);

	// The last consumer out frees everything.
	recorder.Ask(core::HookConsumer::Host, {});
	CHECK(recorder.Nodes(0).empty());
	CHECK(recorder.Stages(0).empty());
	CHECK(recorder.Releases(0).empty());
}

TEST_CASE("a recorder keeps a bounded number of records and worlds", "[render][hooks]") {
	PipelineRecorder recorder;
	recorder.Ask(core::HookConsumer::Panel, core::HookMask(core::HookFamily::Render));
	const FrameResult result;
	const auto draw = [&](uint64_t world) {
		const std::array views{ViewOf(world, "bounded", 0)};
		recorder.BeginFrame(nullptr, views);
		recorder.BeginView(views[0], {}, result);
		recorder.BeginNode(core::Name("node"), core::Name("custom"));
		recorder.EndNode(true);
		recorder.EndFrame({.Outcome = RenderOutcome::Submitted});
	};
	// Two stage records a frame: the view and the frame.
	const uint64_t frames = PipelineRecorder::STAGE_CAPACITY / 2 + 5;
	for (uint64_t frame = 1; frame <= frames; frame++)
		draw(1);
	CHECK(recorder.Stages(0).size() == PipelineRecorder::STAGE_CAPACITY);
	CHECK(recorder.Nodes(0).size() == frames);
	CHECK(recorder.Overwritten() == 10);

	for (uint64_t world = 2; world <= PipelineRecorder::MAX_WORLDS; world++)
		draw(world);
	const uint64_t held = recorder.Overwritten();
	draw(1000);
	// World 1 drew longest ago, so its records made room.
	const auto nodes = recorder.Nodes(0);
	CHECK(std::ranges::none_of(nodes, [](const auto &node) { return node.Source.World == 1; }));
	CHECK(recorder.Overwritten() == held + frames + PipelineRecorder::STAGE_CAPACITY);
	CHECK(std::ranges::is_sorted(nodes, {}, [](const auto &node) { return node.Source.Sequence; }));

	// A restarted renderer goes on where the one that shut down stopped.
	const uint64_t latest = recorder.Latest();
	const uint64_t lost = recorder.Overwritten();
	PipelineRecorder restarted;
	restarted.Continue(recorder);
	CHECK(restarted.Families().AskedBy(core::HookConsumer::Panel).Has(core::HookFamily::Render));
	CHECK(restarted.Nodes(0).size() == nodes.size());
	CHECK(restarted.Overwritten() == lost);
	const std::array views{ViewOf(1000, "bounded", 0)};
	restarted.BeginFrame(nullptr, views);
	restarted.EndFrame({.Outcome = RenderOutcome::Submitted});
	const auto after = restarted.Stages(latest);
	REQUIRE(after.size() == 1);
	CHECK(after[0].Source.Frame == frames + PipelineRecorder::MAX_WORLDS + 1);
}
