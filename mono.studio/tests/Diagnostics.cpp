#include "FrameGraphSampler.hpp"
#include "FrameGraphSnapshot.hpp"
#include "GpuGraphFrames.hpp"
#include "PhysicsProfiler.hpp"
#include "ProfilerFlame.hpp"
#include "TimelineBar.hpp"

#include <engine/core/CoreWait.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Paths.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/WorkerLanes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <imgui.h>
#include <imgui_internal.h>
#include <optional>
#include <set>
#include <string>
#include <studio/Diagnostics.hpp>
#include <vector>

TEST_SUITE_ID("studio.diagnostics")
TEST_DEPENDS("engine.core.framegraph")
TEST_DEPENDS("engine.examples.scene")
TEST_DEPENDS("engine.physics.pipeline")

using engine::core::FrameGraph;
using engine::core::FrameSpan;
using studio::AccumulateDiagnosticSpans;
using studio::AppendUnaccountedDiagnosticSpans;
using studio::DescribeDeviceSpan;
using studio::DescribeDiagnosticSpan;
using studio::DescribeHeldFrames;
using studio::DiagnosticAggregation;
using studio::DiagnosticSpan;
using studio::FilterDiagnosticSpans;
using studio::FinishDiagnosticAverage;
using studio::FitReportedDiagnosticTimeline;
using studio::FocusDiagnosticSpans;
using studio::LayoutDiagnosticRows;
using studio::SelectHeapHistorySnapshot;
using studio::ShouldReplaceDiagnosticSnapshot;

TEST_CASE("pausing frame graph collection freezes the panel and resumes clean", "[studio][diagnostics]") {
	SECTION("frame graph recording serves live consumers while its panel is paused") {
		using studio::frame_graph_detail::ShouldRecordFrameGraph;
		CHECK_FALSE(ShouldRecordFrameGraph(false, false, false));
		CHECK_FALSE(ShouldRecordFrameGraph(false, true, false));
		CHECK(ShouldRecordFrameGraph(true, false, false));
		CHECK_FALSE(ShouldRecordFrameGraph(true, true, false));
		for (const bool visible : {false, true}) {
			for (const bool paused : {false, true}) {
				CHECK(ShouldRecordFrameGraph(visible, paused, true));
			}
		}
	}

	SECTION("pausing frame graph collection retains the owned snapshot and resumes a clean history") {
		using studio::frame_graph_detail::ShouldRecordFrameGraph;
		struct RestoreRecording {
			bool Enabled = FrameGraph::IsEnabled();
			~RestoreRecording() {
				FrameGraph::SetEnabled(Enabled);
			}
		};
		const RestoreRecording restore;
		FrameGraph::SetEnabled(false);
		FrameGraph::SetEnabled(ShouldRecordFrameGraph(true, false, false));
		FrameGraph::BeginFrame();
		{ ENGINE_PROFILE("owned before pause"); }
		FrameGraph::EndFrame();
		REQUIRE(FrameGraph::HistoryFrames() == 1);

		std::vector<DiagnosticSpan> owned;
		AccumulateDiagnosticSpans(FrameGraph::Spans(), owned);
		FinishDiagnosticAverage(owned, 1);
		REQUIRE(owned.size() == 1);
		const float retainedMilliseconds = owned.front().Milliseconds;

		// A separate consumer keeps collecting without changing the panel's copy.
		FrameGraph::SetEnabled(ShouldRecordFrameGraph(true, true, true));
		FrameGraph::BeginFrame();
		{ ENGINE_PROFILE("other live consumer"); }
		FrameGraph::EndFrame();
		CHECK(FrameGraph::HistoryFrames() == 2);
		CHECK(owned.front().Name == "owned before pause");
		CHECK(owned.front().Milliseconds == retainedMilliseconds);

		FrameGraph::SetEnabled(ShouldRecordFrameGraph(true, true, false));
		FrameGraph::BeginFrame();
		{ ENGINE_PROFILE("discarded while paused"); }
		FrameGraph::EndFrame();
		CHECK_FALSE(FrameGraph::IsEnabled());
		CHECK(FrameGraph::Spans().empty());
		CHECK(FrameGraph::HistoryFrames() == 0);
		CHECK(owned.front().Name == "owned before pause");
		CHECK(owned.front().Milliseconds == retainedMilliseconds);

		FrameGraph::SetEnabled(ShouldRecordFrameGraph(true, false, false));
		FrameGraph::BeginFrame();
		{ ENGINE_PROFILE("fresh after resume"); }
		FrameGraph::EndFrame();
		REQUIRE(FrameGraph::Spans().size() == 1);
		CHECK(FrameGraph::Spans().front().Name == "fresh after resume");
		CHECK(FrameGraph::HistoryFrames() == 1);
		CHECK(FrameGraph::RecentMaximum("owned before pause") == 0.0f);
	}

	SECTION("frame graph counters freeze while paused and refresh on resume") {
		engine::render::FrameStatistics statistics;
		statistics.Record(1.0, 1.0f / 60.0f);

		engine::render::FrameSummary presentation{};
		bool hasPresentation = false;
		size_t droppedGpuMarks = 0;
		size_t droppedMarkReads = 0;
		const auto readDroppedMarks = [&droppedMarkReads] { return ++droppedMarkReads; };

		studio::frame_graph_detail::UpdateFrameGraphCounters(
			presentation, hasPresentation, droppedGpuMarks, false, statistics, readDroppedMarks
		);
		REQUIRE(hasPresentation);
		CHECK(presentation.CurrentMilliseconds == Catch::Approx(1000.0f / 60.0f));
		CHECK(droppedGpuMarks == 1);
		CHECK(droppedMarkReads == 1);

		statistics.Record(2.0, 0.001f);
		studio::frame_graph_detail::UpdateFrameGraphCounters(
			presentation, hasPresentation, droppedGpuMarks, true, statistics, readDroppedMarks
		);
		CHECK(presentation.CurrentMilliseconds == Catch::Approx(1000.0f / 60.0f));
		CHECK(droppedGpuMarks == 1);
		CHECK(droppedMarkReads == 1);

		studio::frame_graph_detail::UpdateFrameGraphCounters(
			presentation, hasPresentation, droppedGpuMarks, false, statistics, readDroppedMarks
		);
		CHECK(presentation.CurrentMilliseconds == Catch::Approx(1.0f));
		CHECK(droppedGpuMarks == 2);
		CHECK(droppedMarkReads == 2);
	}
}

TEST_CASE("heap windows and owner, domain and focus filters keep valid trees", "[studio][diagnostics]") {
	SECTION("heap window aggregation treats absent tags as zero") {
		using engine::core::HeapHistorySnapshot;
		using engine::core::HeapSample;
		const std::array snapshots{
			HeapHistorySnapshot{
				.Sample = HeapSample{.Seconds = 1.0, .LiveBytes = 100, .LiveBlocks = 10},
				.InclusiveBytes = {100, 60, 30}
			},
			HeapHistorySnapshot{
				.Sample = HeapSample{.Seconds = 2.0, .LiveBytes = 200, .LiveBlocks = 20},
				.InclusiveBytes = {200, 50, 0, 90}
			},
		};

		HeapHistorySnapshot selected;
		REQUIRE(SelectHeapHistorySnapshot(snapshots, DiagnosticAggregation::Latest, selected));
		CHECK(selected.Sample.Seconds == 2.0);
		CHECK(selected.InclusiveBytes == std::vector<int64_t>{200, 50, 0, 90});

		REQUIRE(SelectHeapHistorySnapshot(snapshots, DiagnosticAggregation::Average, selected));
		CHECK(selected.Sample.Seconds == 2.0);
		CHECK(selected.Sample.LiveBytes == 150);
		CHECK(selected.Sample.LiveBlocks == 15);
		CHECK(selected.InclusiveBytes == std::vector<int64_t>{150, 55, 15, 45});

		REQUIRE(SelectHeapHistorySnapshot(snapshots, DiagnosticAggregation::Maximum, selected));
		CHECK(selected.Sample.Seconds == 2.0);
		CHECK(selected.InclusiveBytes == std::vector<int64_t>{200, 50, 0, 90});

		REQUIRE(SelectHeapHistorySnapshot(snapshots, DiagnosticAggregation::Minimum, selected));
		CHECK(selected.Sample.Seconds == 1.0);
		CHECK(selected.InclusiveBytes == std::vector<int64_t>{100, 60, 30});
	}

	SECTION("empty heap window leaves its prior selection intact") {
		engine::core::HeapHistorySnapshot selected{
			.Sample = engine::core::HeapSample{.Seconds = 3.0, .LiveBytes = 42, .LiveBlocks = 1},
			.InclusiveBytes = {42},
		};
		CHECK_FALSE(SelectHeapHistorySnapshot({}, DiagnosticAggregation::Latest, selected));
		CHECK(selected.Sample.LiveBytes == 42);
		CHECK(selected.InclusiveBytes == std::vector<int64_t>{42});
	}

	SECTION("owner filters retain valid product trees") {
		using engine::core::ProfileOwner;

		const std::array spans{
			DiagnosticSpan{.Name = "Application", .Owner = ProfileOwner::Studio},
			DiagnosticSpan{.Name = "presentation", .Depth = 1, .Parent = 0, .Owner = ProfileOwner::Studio},
			DiagnosticSpan{.Name = "client runtime", .Depth = 2, .Parent = 1, .Owner = ProfileOwner::Client},
			DiagnosticSpan{.Name = "Universe::Tick", .Depth = 3, .Parent = 2, .Owner = ProfileOwner::Engine},
			DiagnosticSpan{.Name = "interface", .Depth = 2, .Parent = 1, .Owner = ProfileOwner::Studio},
		};

		std::vector<DiagnosticSpan> filtered;
		FilterDiagnosticSpans(spans, ProfileOwner::Studio, filtered);
		REQUIRE(filtered.size() == 3);
		CHECK(filtered[0].Name == "Application");
		CHECK(filtered[1].Parent == 0);
		CHECK(filtered[2].Parent == 1);
		CHECK(filtered[2].Depth == 2);

		FilterDiagnosticSpans(spans, ProfileOwner::Engine, filtered);
		REQUIRE(filtered.size() == 1);
		CHECK(filtered[0].Name == "Universe::Tick");
		CHECK(filtered[0].Parent == FrameGraph::NO_PARENT);
		CHECK(filtered[0].Depth == 0);

		FilterDiagnosticSpans(spans, ProfileOwner::All, filtered);
		REQUIRE(filtered.size() == spans.size());
		CHECK(filtered[3].Parent == 2);
	}

	SECTION("domain filters split simulation from render work") {
		using engine::core::ProfileCategory;
		using engine::core::ProfileDomain;

		const std::array spans{
			DiagnosticSpan{.Name = "frame", .Category = ProfileCategory::Engine},
			DiagnosticSpan{
				.Name = "Universe::Tick", .Depth = 1, .Parent = 0, .Category = ProfileCategory::Simulation
			},
			DiagnosticSpan{.Name = "physics", .Depth = 2, .Parent = 1, .Category = ProfileCategory::Physics},
			DiagnosticSpan{
				.Name = "render preparation", .Depth = 1, .Parent = 0, .Category = ProfileCategory::Render
			},
			DiagnosticSpan{.Name = "gpu shadow", .Depth = 2, .Parent = 3, .Category = ProfileCategory::Gpu},
		};

		std::vector<DiagnosticSpan> filtered;
		FilterDiagnosticSpans(spans, ProfileDomain::Simulation, filtered);
		REQUIRE(filtered.size() == 2);
		CHECK(filtered[0].Name == "Universe::Tick");
		CHECK(filtered[0].Parent == FrameGraph::NO_PARENT);
		CHECK(filtered[1].Parent == 0);

		FilterDiagnosticSpans(spans, ProfileDomain::Render, filtered);
		REQUIRE(filtered.size() == 2);
		CHECK(filtered[0].Name == "render preparation");
		CHECK(filtered[1].Name == "gpu shadow");
		CHECK(filtered[1].Depth == 1);
	}

	SECTION("flame graph focus retains one selected subtree") {
		const std::array spans{
			DiagnosticSpan{.Name = "frame", .StartMilliseconds = 0.0f, .Milliseconds = 10.0f},
			DiagnosticSpan{
				.Name = "renderer", .Depth = 1, .Parent = 0, .StartMilliseconds = 4.0f, .Milliseconds = 2.0f
			},
			DiagnosticSpan{
				.Name = "cull", .Depth = 2, .Parent = 1, .StartMilliseconds = 5.0f, .Milliseconds = 0.5f
			},
			DiagnosticSpan{.Name = "present", .Depth = 1, .Parent = 0, .StartMilliseconds = 8.0f},
		};

		std::vector<DiagnosticSpan> focused;
		std::vector<uint32_t> sourceIndices;
		FocusDiagnosticSpans(spans, 1, focused, sourceIndices);

		REQUIRE(focused.size() == 2);
		CHECK(sourceIndices == std::vector<uint32_t>{1, 2});
		CHECK(focused[0].Name == "renderer");
		CHECK(focused[0].Parent == FrameGraph::NO_PARENT);
		CHECK(focused[0].Depth == 0);
		CHECK(focused[1].Name == "cull");
		CHECK(focused[1].Parent == 0);
		CHECK(focused[1].Depth == 1);
		// The root starts the focused axis, so it fills a graph scaled to its duration.
		CHECK(focused[0].StartMilliseconds == 0.0f);
		CHECK(focused[1].StartMilliseconds == 1.0f);

		FocusDiagnosticSpans(spans, 99, focused, sourceIndices);
		CHECK(focused.empty());
		CHECK(sourceIndices.empty());
	}
}

TEST_CASE("the profilers keep reported work and its ancestors", "[studio][diagnostics]") {
	SECTION("timeline bars fit at the right edge and in narrow panels") {
		for (const float width : {0.0f, 0.5f, 1.0f, 100.0f}) {
			for (const float start : {-1.0f, 0.0f, width - 0.25f, width, width + 1.0f}) {
				for (const float duration : {0.0f, 0.001f, 1.0f, 200.0f}) {
					const auto bar = studio::FitTimelineBar(start, duration, width);
					CAPTURE(width, start, duration);
					CHECK(bar.Left >= 0.0f);
					CHECK(bar.Right <= width);
					CHECK(bar.Right - bar.Left >= std::min(width, 1.0f));
				}
			}
		}
		const auto bar = studio::FitTimelineBar(25.0f, 30.0f, 100.0f);
		CHECK(bar.Left == 25.0f);
		CHECK(bar.Right == 55.0f);
	}

	SECTION("profiler flame filtering reparents around reported workers") {
		const std::array spans{
			DiagnosticSpan{.Name = "root"},
			DiagnosticSpan{.Name = "worker", .Depth = 1, .Parent = 0, .Reported = true},
			DiagnosticSpan{.Name = "measured child", .Depth = 2, .Parent = 1},
		};
		std::vector<DiagnosticSpan> measured;
		studio::MeasuredProfilerSpans(spans, measured);
		REQUIRE(measured.size() == 2);
		CHECK(measured[0].Parent == FrameGraph::NO_PARENT);
		CHECK(measured[1].Parent == 0);
		CHECK(measured[1].Depth == 1);
		std::vector<uint32_t> rows;
		CHECK(LayoutDiagnosticRows(measured, rows) == 2);
		CHECK(rows[1] == 1);
	}

	SECTION("physics profiler retains reported work and its scheduler ancestors") {
		using engine::core::ProfileCategory;
		const std::array spans{
			FrameSpan{.Name = "world", .Parent = FrameGraph::NO_PARENT, .Category = ProfileCategory::ECS},
			FrameSpan{.Name = "phase", .Depth = 1, .Parent = 0, .Category = ProfileCategory::ECS},
			FrameSpan{
				.Name = "physics.worker",
				.Depth = 2,
				.Parent = 1,
				.Category = ProfileCategory::ECS,
				.Reported = true
			},
			FrameSpan{
				.Name = "unrelated ecs", .Parent = FrameGraph::NO_PARENT, .Category = ProfileCategory::ECS
			},
		};
		std::vector<bool> selected;
		studio::PhysicsProfilerSpanMask(spans, selected);
		CHECK(selected == std::vector<bool>{true, true, true, false});
	}

	SECTION("physics profiler retains the last Slide reading between physics ticks") {
		struct RestoreAssets {
			std::filesystem::path Previous;
			~RestoreAssets() {
				engine::core::Paths::SetAssetsOverride(Previous);
			}
		};
		const RestoreAssets restoreAssets{engine::core::Paths::Assets()};
		engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");

		engine::ecs::Store store("studio.physics-profiler.slide");
		engine::ecs::Scheduler systems;
		std::string error;
		REQUIRE(
			engine::examples::LoadScene(store, systems, engine::examples::ExamplePath("Slide.luau"), error)
		);
		engine::physics::PreparePhysicsWorld(store);
		engine::physics::RegisterPhysicsSystems(systems);
		engine::scene::PrepareGravity(store);
		engine::scene::RegisterGravitySystem(systems);

		FrameGraph::SetEnabled(true);
		struct DisableFrameGraph {
			~DisableFrameGraph() {
				FrameGraph::SetEnabled(false);
			}
		};
		const DisableFrameGraph disableFrameGraph;
		FrameGraph::BeginFrame();
		systems.Tick(store, 1.0f / 60.0f);
		FrameGraph::EndFrame();

		std::vector<DiagnosticSpan> captured;
		REQUIRE(studio::CapturePhysicsProfilerSpans(FrameGraph::Spans(), captured));
		REQUIRE_FALSE(captured.empty());
		CHECK(std::any_of(captured.begin(), captured.end(), [](const DiagnosticSpan &span) {
			return span.Name == "physics.integrate" && span.Milliseconds > 0.0f;
		}));

		const std::vector<DiagnosticSpan> prior = captured;
		FrameGraph::BeginFrame();
		{ ENGINE_PROFILE("studio render-only fixture"); }
		FrameGraph::EndFrame();
		CHECK_FALSE(studio::CapturePhysicsProfilerSpans(FrameGraph::Spans(), captured));
		CHECK(captured.size() == prior.size());
		CHECK(captured.front().Name == prior.front().Name);
		CHECK(captured.front().Milliseconds == prior.front().Milliseconds);
	}

	SECTION("the tooltip of a join lists its workers, each with its worlds") {
		const std::vector<DiagnosticSpan> spans{
			{.Name = "jobs.assigned", .Depth = 0},
			{.Name = "jobs.join.assigned", .Depth = 1, .Parent = 0, .Milliseconds = 8.0f},
			{.Name = "worker 0", .Depth = 1, .Parent = 0, .Milliseconds = 7.5f, .Reported = true},
			{.Name = "server", .Depth = 2, .Parent = 2, .Milliseconds = 7.0f, .Reported = true},
			{.Name = "ecs.systems", .Depth = 3, .Parent = 3, .Milliseconds = 6.0f, .Reported = true},
			{.Name = "worker 1", .Depth = 1, .Parent = 0, .Milliseconds = 5.5f, .Reported = true},
			{.Name = "client", .Depth = 2, .Parent = 5, .Milliseconds = 5.0f, .Reported = true},
			{.Name = "jobs.assigned", .Depth = 0},
			{.Name = "worker 0", .Depth = 1, .Parent = 7, .Milliseconds = 1.0f, .Reported = true},
		};
		CHECK(studio::JoinedWorkerSpans(spans, 1) == std::vector<uint32_t>{2, 3, 5, 6});
		CHECK(studio::JoinedWorkerSpans(spans, 0).empty());
		CHECK(studio::JoinedWorkerSpans(spans, spans.size()).empty());
	}

	SECTION("studio profiling macros submit studio ownership") {
		FrameGraph::SetEnabled(true);
		FrameGraph::BeginFrame();
		{ ENGINE_PROFILE("studio binding"); }
		FrameGraph::EndFrame();

		const bool owned = FrameGraph::Spans().size() == 1 &&
						   FrameGraph::Spans()[0].Owner == engine::core::ProfileOwner::Studio;
		FrameGraph::SetEnabled(false);
		CHECK(owned);
	}

	SECTION("frame extrema retain one complete hierarchy") {
		const std::array frames{
			std::vector<DiagnosticSpan>{
				DiagnosticSpan{.Name = "frame", .Milliseconds = 8.0f},
				DiagnosticSpan{.Name = "simulation", .Depth = 1, .Parent = 0, .Milliseconds = 7.0f},
			},
			std::vector<DiagnosticSpan>{
				DiagnosticSpan{.Name = "frame", .Milliseconds = 20.0f},
				DiagnosticSpan{.Name = "render", .Depth = 1, .Parent = 0, .Milliseconds = 19.0f},
			},
		};
		const std::array milliseconds{8.0f, 20.0f};

		size_t selected = 0;
		for (size_t index = 1; index < frames.size(); index++) {
			if (ShouldReplaceDiagnosticSnapshot(
					DiagnosticAggregation::Maximum, true, milliseconds[selected], milliseconds[index]
				)) {
				selected = index;
			}
		}
		CHECK(frames[selected][1].Name == "render");
		CHECK(frames[selected][1].Milliseconds == 19.0f);

		selected = 0;
		for (size_t index = 1; index < frames.size(); index++) {
			if (ShouldReplaceDiagnosticSnapshot(
					DiagnosticAggregation::Minimum, true, milliseconds[selected], milliseconds[index]
				)) {
				selected = index;
			}
		}
		CHECK(frames[selected][1].Name == "simulation");
		CHECK(frames[selected][1].Milliseconds == 7.0f);
	}

	SECTION("every diagnostic span has an explanatory tooltip") {
		CHECK(
			DescribeDiagnosticSpan("content.demand", engine::core::ProfileCategory::Assets, false)
				.find("references changed") != std::string_view::npos
		);
		CHECK_FALSE(
			DescribeDiagnosticSpan("runtime.system", engine::core::ProfileCategory::ECS, false).empty()
		);
		CHECK(
			DescribeDiagnosticSpan("worker", engine::core::ProfileCategory::ECS, true)
				.find("another worker") != std::string_view::npos
		);
		CHECK(
			DescribeDiagnosticSpan("unaccounted", engine::core::ProfileCategory::Engine, false)
				.find("not covered") != std::string_view::npos
		);
		CHECK(
			DescribeDiagnosticSpan(engine::core::CORE_WAIT_SPAN, engine::core::ProfileCategory::Idle, false)
				.find("every core was busy") != std::string_view::npos
		);
		// A pass on the GPU is no CPU work.
		for (const std::string_view pass : {"gpu some-authored-node", "gpu frame", "unaccounted"}) {
			CHECK(DescribeDeviceSpan(pass).find("GPU") != std::string_view::npos);
			CHECK_FALSE(DescribeDeviceSpan(pass).starts_with("CPU"));
		}
	}

	SECTION("a pass and a known scope are told apart by what they do") {
		using engine::core::ProfileCategory;
		const std::string_view generic = DescribeDeviceSpan("gpu some-authored-node");
		std::set<std::string_view> told;
		// Nodes, parts of nodes, and device work beside the graph.
		for (const std::string_view pass :
			 {"gpu gbuffer",
			  "gpu shadow",
			  "gpu shadow.far",
			  "gpu ray-trace.denoise",
			  "gpu transparent-passes",
			  "gpu terrain-prepare",
			  "gpu group-cull",
			  "gpu mesh deform",
			  "gpu device bodies",
			  "gpu texture upload",
			  "gpu imagegraph Clock"}) {
			INFO(pass);
			CHECK(DescribeDeviceSpan(pass) != generic);
			CHECK(told.insert(DescribeDeviceSpan(pass)).second);
			CHECK(DescribeDeviceSpan(pass).find("**") == std::string_view::npos);
		}
		// Every kind of node that an author can place.
		engine::graph::RegisterRenderNodeKinds();
		for (const engine::graph::NodeKindSpec &kind : engine::graph::NodeCatalogue::All()) {
			INFO(kind.Kind.Text());
			const std::string_view text = DescribeDeviceSpan("gpu " + std::string(kind.Kind.Text()));
			CHECK(text != generic);
			CHECK(text.size() <= 400);
			CHECK(text.find("**") == std::string_view::npos);
			CHECK_FALSE(DescribeDiagnosticSpan(kind.Kind.Text(), ProfileCategory::Render, false).empty());
		}
		CHECK(
			DescribeDiagnosticSpan("physics.solve", ProfileCategory::Physics, false) !=
			DescribeDiagnosticSpan("physics.rope", ProfileCategory::Physics, false)
		);
		// A name that means a pass to the renderer means nothing of the kind elsewhere.
		CHECK(
			DescribeDiagnosticSpan("camera", ProfileCategory::Engine, false) ==
			DescribeDiagnosticSpan("some scope", ProfileCategory::Engine, false)
		);
	}

	SECTION("a paused graph says whose frames it holds and how old they are") {
		CHECK(DescribeHeldFrames("Tuft", "Tuft", 12.9) == "Tuft, 12 s ago");
		CHECK(DescribeHeldFrames("Tuft", "Space Demo", 200.0) == "Tuft, 3 min ago, not Space Demo");
		CHECK(DescribeHeldFrames("Tuft", "", 7300.0) == "Tuft, 2 h ago, not what is shown now");
		CHECK(DescribeHeldFrames("", "", -1.0) == "no world, 0 s ago");
	}
}

TEST_CASE("a still world is drawn a few times for the GPU graph and then rests", "[studio][diagnostics]") {
	studio::GpuGraphFrames wants;
	const auto drawn = [&](bool recording, bool precise, size_t viewport) {
		uint32_t frames = 0;
		for (uint32_t frame = 0; frame < studio::GpuGraphFrames::FRAMES_ASKED * 2; frame++)
			frames += wants.Next(recording, precise, viewport) ? 1 : 0;
		return frames;
	};
	CHECK(drawn(false, false, 0) == 0);
	CHECK(drawn(true, false, 0) == studio::GpuGraphFrames::FRAMES_ASKED);
	CHECK(drawn(true, false, 0) == 0);
	// Another range per pass, another viewport, and a pause that ended.
	CHECK(drawn(true, true, 0) == studio::GpuGraphFrames::FRAMES_ASKED);
	CHECK(drawn(true, true, 2) == studio::GpuGraphFrames::FRAMES_ASKED);
	CHECK(drawn(false, true, 2) == 0);
	CHECK(drawn(true, true, 2) == studio::GpuGraphFrames::FRAMES_ASKED);
}

TEST_CASE("averaging frames merges matching rows and keeps the rest", "[studio][diagnostics]") {
	SECTION("averaging retains repeated scheduler trees") {
		const std::array frame{
			FrameSpan{.Name = "world", .Depth = 0, .Parent = FrameGraph::NO_PARENT},
			FrameSpan{.Name = "ecs.systems", .Depth = 1, .Parent = 0, .Milliseconds = 2.0f},
			FrameSpan{.Name = "post-simulation", .Depth = 2, .Parent = 1, .Milliseconds = 0.5f},
			FrameSpan{.Name = "world", .Depth = 0, .Parent = FrameGraph::NO_PARENT},
			FrameSpan{.Name = "ecs.systems", .Depth = 1, .Parent = 3, .Milliseconds = 3.0f},
			FrameSpan{.Name = "post-simulation", .Depth = 2, .Parent = 4, .Milliseconds = 0.75f},
		};

		std::vector<DiagnosticSpan> totals;
		AccumulateDiagnosticSpans(frame, totals);
		FinishDiagnosticAverage(totals, 1);

		REQUIRE(totals.size() == frame.size());
		CHECK(totals[1].Name == "ecs.systems");
		CHECK(totals[4].Name == "ecs.systems");
		CHECK(totals[1].Parent == 0);
		CHECK(totals[4].Parent == 3);
		CHECK(totals[2].Name == "post-simulation");
		CHECK(totals[5].Name == "post-simulation");
		CHECK(totals[2].Milliseconds == 0.5f);
		CHECK(totals[5].Milliseconds == 0.75f);
	}

	SECTION("same-name siblings keep their ordinal across frames") {
		const std::array frame{
			FrameSpan{.Name = "root", .Depth = 0, .Parent = FrameGraph::NO_PARENT},
			FrameSpan{.Name = "tick", .Depth = 1, .Parent = 0, .Milliseconds = 1.0f},
			FrameSpan{.Name = "tick", .Depth = 1, .Parent = 0, .Milliseconds = 2.0f},
		};

		std::vector<DiagnosticSpan> totals;
		AccumulateDiagnosticSpans(frame, totals);
		AccumulateDiagnosticSpans(frame, totals);
		FinishDiagnosticAverage(totals, 2);

		REQUIRE(totals.size() == 3);
		CHECK(totals[1].Milliseconds == 1.0f);
		CHECK(totals[2].Milliseconds == 2.0f);
		CHECK(totals[1].Occurrences == 2);
		CHECK(totals[2].Occurrences == 2);
	}

	SECTION("alternating frame shapes accumulate into the same rows") {
		// A presented frame that ran a simulation tick and one that did not, which
		// is how frames arrive when the display outpaces the tick rate.
		const std::array ticked{
			FrameSpan{.Name = "root", .Depth = 0, .Parent = FrameGraph::NO_PARENT, .Milliseconds = 5.0f},
			FrameSpan{.Name = "tick", .Depth = 1, .Parent = 0, .Milliseconds = 2.0f},
			FrameSpan{.Name = "present", .Depth = 1, .Parent = 0, .Milliseconds = 3.0f},
		};
		const std::array idle{
			FrameSpan{.Name = "root", .Depth = 0, .Parent = FrameGraph::NO_PARENT, .Milliseconds = 1.0f},
			FrameSpan{.Name = "present", .Depth = 1, .Parent = 0, .Milliseconds = 1.0f},
		};

		std::vector<DiagnosticSpan> totals;
		for (int pair = 0; pair < 4; pair++) {
			AccumulateDiagnosticSpans(ticked, totals);
			AccumulateDiagnosticSpans(idle, totals);
		}

		REQUIRE(totals.size() == 3);
		CHECK(totals[0].Name == "root");
		CHECK(totals[0].Occurrences == 8);
		CHECK(totals[0].Milliseconds == 24.0f);
		CHECK(totals[1].Name == "tick");
		CHECK(totals[1].Occurrences == 4);
		CHECK(totals[1].Milliseconds == 8.0f);
		CHECK(totals[2].Name == "present");
		CHECK(totals[2].Parent == 0);
		CHECK(totals[2].Occurrences == 8);
		CHECK(totals[2].Milliseconds == 16.0f);

		// A window that starts again reuses the vector, and a retained mapping
		// must not write through rows that are no longer there.
		totals.clear();
		AccumulateDiagnosticSpans(idle, totals);
		AccumulateDiagnosticSpans(ticked, totals);
		REQUIRE(totals.size() == 3);
		CHECK(totals[1].Name == "present");
		CHECK(totals[1].Occurrences == 2);
		CHECK(totals[2].Name == "tick");
		CHECK(totals[2].Occurrences == 1);
	}

	SECTION("averaging retains rows absent from a later frame") {
		const std::array first{
			FrameSpan{.Name = "root", .Depth = 0, .Parent = FrameGraph::NO_PARENT},
			FrameSpan{.Name = "optional", .Depth = 1, .Parent = 0, .Milliseconds = 3.0f},
			FrameSpan{.Name = "stable", .Depth = 1, .Parent = 0, .Milliseconds = 4.0f},
		};
		const std::array smaller{
			FrameSpan{.Name = "root", .Depth = 0, .Parent = FrameGraph::NO_PARENT},
			FrameSpan{.Name = "stable", .Depth = 1, .Parent = 0, .Milliseconds = 6.0f},
		};

		std::vector<DiagnosticSpan> totals;
		AccumulateDiagnosticSpans(first, totals);
		AccumulateDiagnosticSpans(smaller, totals);
		FinishDiagnosticAverage(totals, 2);

		REQUIRE(totals.size() == 3);
		CHECK(totals[1].Name == "optional");
		CHECK(totals[1].Milliseconds == 1.5f);
		CHECK(totals[2].Name == "stable");
		CHECK(totals[2].Parent == 0);
		CHECK(totals[2].Milliseconds == 5.0f);
	}

	SECTION("averaging repeats smaller frames against retained rows") {
		const std::array first{
			FrameSpan{.Name = "root", .Depth = 0, .Parent = FrameGraph::NO_PARENT},
			FrameSpan{.Name = "optional", .Depth = 1, .Parent = 0, .Milliseconds = 2.0f},
			FrameSpan{.Name = "stable", .Depth = 1, .Parent = 0, .Milliseconds = 2.0f},
		};
		const std::array smaller{
			FrameSpan{.Name = "root", .Depth = 0, .Parent = FrameGraph::NO_PARENT},
			FrameSpan{.Name = "stable", .Depth = 1, .Parent = 0, .Milliseconds = 6.0f},
		};

		std::vector<DiagnosticSpan> totals;
		AccumulateDiagnosticSpans(first, totals);
		AccumulateDiagnosticSpans(smaller, totals);
		AccumulateDiagnosticSpans(smaller, totals);
		AccumulateDiagnosticSpans(smaller, totals);
		FinishDiagnosticAverage(totals, 4);

		REQUIRE(totals.size() == 3);
		CHECK(totals[1].Occurrences == 1);
		CHECK(totals[2].Occurrences == 4);
		CHECK(totals[2].Milliseconds == 5.0f);
	}

	SECTION("averaged GPU timings use available timestamp samples") {
		using engine::core::ProfileCategory;
		const std::array first{
			FrameSpan{.Name = "submit", .Depth = 0, .Parent = FrameGraph::NO_PARENT, .Milliseconds = 10.0f},
			FrameSpan{
				.Name = "gpu composite",
				.Depth = 1,
				.Parent = 0,
				.Milliseconds = 0.125f,
				.Category = ProfileCategory::Gpu,
				.Reported = true,
			},
		};
		const std::array second{
			FrameSpan{.Name = "submit", .Depth = 0, .Parent = FrameGraph::NO_PARENT, .Milliseconds = 10.0f},
			FrameSpan{
				.Name = "gpu composite",
				.Depth = 1,
				.Parent = 0,
				.Milliseconds = 0.25f,
				.Category = ProfileCategory::Gpu,
				.Reported = true,
			},
		};

		std::vector<DiagnosticSpan> totals;
		AccumulateDiagnosticSpans(first, totals);
		AccumulateDiagnosticSpans(second, totals);
		FinishDiagnosticAverage(totals, 250);

		REQUIRE(totals.size() == 2);
		CHECK(totals[0].Milliseconds == Catch::Approx(0.08f));
		CHECK(totals[1].Occurrences == 2);
		CHECK(totals[1].Milliseconds == Catch::Approx(0.1875f));
	}

	SECTION("averaging does not merge same-named CPU and GPU spans") {
		using engine::core::ProfileCategory;
		const std::array first{
			FrameSpan{.Name = "frame", .Depth = 0, .Parent = FrameGraph::NO_PARENT},
			FrameSpan{
				.Name = "composite",
				.Depth = 1,
				.Parent = 0,
				.Milliseconds = 6.0f,
				.Category = ProfileCategory::Render,
			},
			FrameSpan{
				.Name = "composite",
				.Depth = 1,
				.Parent = 0,
				.Milliseconds = 0.4f,
				.Category = ProfileCategory::Gpu,
				.Reported = true,
			},
		};
		const std::array second{
			FrameSpan{.Name = "frame", .Depth = 0, .Parent = FrameGraph::NO_PARENT},
			FrameSpan{
				.Name = "composite",
				.Depth = 1,
				.Parent = 0,
				.Milliseconds = 0.2f,
				.Category = ProfileCategory::Gpu,
				.Reported = true,
			},
		};

		std::vector<DiagnosticSpan> totals;
		AccumulateDiagnosticSpans(first, totals);
		AccumulateDiagnosticSpans(second, totals);
		FinishDiagnosticAverage(totals, 2);

		REQUIRE(totals.size() == 3);
		CHECK(totals[1].Category == ProfileCategory::Render);
		CHECK(totals[1].Milliseconds == Catch::Approx(3.0f));
		CHECK(totals[1].Occurrences == 1);
		CHECK(totals[2].Category == ProfileCategory::Gpu);
		CHECK(totals[2].Milliseconds == Catch::Approx(0.3f));
		CHECK(totals[2].Occurrences == 2);
	}

	SECTION("averaging falls back when the same span rows change order") {
		const std::array first{
			FrameSpan{.Name = "root", .Depth = 0, .Parent = FrameGraph::NO_PARENT},
			FrameSpan{.Name = "update", .Depth = 1, .Parent = 0, .Milliseconds = 1.0f},
			FrameSpan{.Name = "render", .Depth = 1, .Parent = 0, .Milliseconds = 2.0f},
		};
		const std::array reordered{
			FrameSpan{.Name = "root", .Depth = 0, .Parent = FrameGraph::NO_PARENT},
			FrameSpan{.Name = "render", .Depth = 1, .Parent = 0, .Milliseconds = 20.0f},
			FrameSpan{.Name = "update", .Depth = 1, .Parent = 0, .Milliseconds = 10.0f},
		};

		std::vector<DiagnosticSpan> totals;
		AccumulateDiagnosticSpans(first, totals);
		AccumulateDiagnosticSpans(reordered, totals);
		FinishDiagnosticAverage(totals, 2);

		REQUIRE(totals.size() == 3);
		CHECK(totals[1].Name == "update");
		CHECK(totals[1].Milliseconds == 5.5f);
		CHECK(totals[2].Name == "render");
		CHECK(totals[2].Milliseconds == 11.0f);
	}
}

TEST_CASE("reported worker trees fit inside measured wall time", "[studio][diagnostics]") {
	SECTION("reported parallel work fits inside measured wall time") {
		std::vector spans{
			DiagnosticSpan{.Name = "Universe::Tick", .Depth = 0, .Milliseconds = 10.0f},
			DiagnosticSpan{
				.Name = "barrier",
				.Depth = 1,
				.Parent = 0,
				.StartMilliseconds = 0.0f,
				.Milliseconds = 1.0f,
			},
			DiagnosticSpan{
				.Name = "workers",
				.Depth = 1,
				.Parent = 0,
				.StartMilliseconds = 9.0f,
				.Milliseconds = 20.0f,
				.Reported = true,
			},
			DiagnosticSpan{
				.Name = "left",
				.Depth = 2,
				.Parent = 2,
				.Milliseconds = 4.0f,
				.Reported = true,
			},
			DiagnosticSpan{
				.Name = "right",
				.Depth = 2,
				.Parent = 2,
				.Milliseconds = 6.0f,
				.Reported = true,
			},
			DiagnosticSpan{
				.Name = "diagnostics",
				.Depth = 1,
				.Parent = 0,
				.StartMilliseconds = 9.0f,
				.Milliseconds = 1.0f,
			},
		};

		FitReportedDiagnosticTimeline(spans, 10.0f);

		CHECK(spans[2].StartMilliseconds == 1.0f);
		CHECK(spans[2].Milliseconds == 8.0f);
		CHECK(spans[3].StartMilliseconds == 1.0f);
		CHECK(spans[3].Milliseconds == Catch::Approx(3.2f));
		CHECK(spans[4].StartMilliseconds == Catch::Approx(4.2f));
		CHECK(spans[4].Milliseconds == Catch::Approx(4.8f));

		std::vector<uint32_t> rows;
		CHECK(LayoutDiagnosticRows(spans, rows) == 3);
	}

	SECTION("reported trees cannot overlap the next measured sibling") {
		std::vector spans{
			DiagnosticSpan{.Name = "Application", .Depth = 0, .Milliseconds = 10.0f},
			DiagnosticSpan{.Name = "simulation", .Depth = 1, .Parent = 0, .Milliseconds = 6.0f},
			DiagnosticSpan{
				.Name = "workers",
				.Depth = 2,
				.Parent = 1,
				.StartMilliseconds = 5.0f,
				.Milliseconds = 12.0f,
				.Reported = true,
			},
			DiagnosticSpan{
				.Name = "late measured child",
				.Depth = 3,
				.Parent = 2,
				.StartMilliseconds = 7.0f,
				.Milliseconds = 2.0f,
			},
			DiagnosticSpan{
				.Name = "presentation",
				.Depth = 1,
				.Parent = 0,
				.StartMilliseconds = 6.0f,
				.Milliseconds = 4.0f,
			},
		};

		FitReportedDiagnosticTimeline(spans, 10.0f);

		const float simulationEnd = spans[1].StartMilliseconds + spans[1].Milliseconds;
		CHECK(spans[2].StartMilliseconds + spans[2].Milliseconds <= simulationEnd);
		CHECK(spans[3].StartMilliseconds + spans[3].Milliseconds <= simulationEnd);
		CHECK(spans[4].StartMilliseconds >= simulationEnd);
	}

	SECTION("reported children use chronological measured gaps") {
		std::vector spans{
			DiagnosticSpan{.Name = "Application", .Depth = 0, .Milliseconds = 10.0f},
			DiagnosticSpan{
				.Name = "late measured span",
				.Depth = 1,
				.Parent = 0,
				.StartMilliseconds = 7.0f,
				.Milliseconds = 2.0f,
			},
			DiagnosticSpan{
				.Name = "early appended span",
				.Depth = 1,
				.Parent = 0,
				.StartMilliseconds = 1.0f,
				.Milliseconds = 2.0f,
			},
			DiagnosticSpan{
				.Name = "reported child",
				.Depth = 1,
				.Parent = 0,
				.Milliseconds = 1.0f,
				.Reported = true,
			},
		};

		FitReportedDiagnosticTimeline(spans, 10.0f);

		CHECK(spans[3].StartMilliseconds == 3.0f);
		CHECK(spans[3].Milliseconds == 4.0f);
	}

	SECTION("averaged late worker reports fit around earlier parent siblings") {
		const std::array first{
			FrameSpan{
				.Name = "application", .Depth = 0, .Parent = FrameGraph::NO_PARENT, .Milliseconds = 10.0f
			},
			FrameSpan{.Name = "simulation", .Depth = 1, .Parent = 0, .Milliseconds = 4.0f},
			FrameSpan{.Name = "dispatch", .Depth = 2, .Parent = 1, .Milliseconds = 1.0f},
			FrameSpan{
				.Name = "presentation",
				.Depth = 1,
				.Parent = 0,
				.StartMilliseconds = 4.0f,
				.Milliseconds = 6.0f
			},
		};
		const std::array second{
			FrameSpan{
				.Name = "application", .Depth = 0, .Parent = FrameGraph::NO_PARENT, .Milliseconds = 10.0f
			},
			FrameSpan{.Name = "simulation", .Depth = 1, .Parent = 0, .Milliseconds = 4.0f},
			FrameSpan{.Name = "dispatch", .Depth = 2, .Parent = 1, .Milliseconds = 1.0f},
			FrameSpan{
				.Name = "worker",
				.Depth = 2,
				.Parent = 1,
				.StartMilliseconds = 1.0f,
				.Milliseconds = 8.0f,
				.Reported = true,
			},
			FrameSpan{
				.Name = "task",
				.Depth = 3,
				.Parent = 3,
				.StartMilliseconds = 1.0f,
				.Milliseconds = 2.0f,
				.Reported = true,
			},
			FrameSpan{
				.Name = "presentation",
				.Depth = 1,
				.Parent = 0,
				.StartMilliseconds = 4.0f,
				.Milliseconds = 6.0f
			},
		};

		std::vector<DiagnosticSpan> totals;
		AccumulateDiagnosticSpans(first, totals);
		AccumulateDiagnosticSpans(second, totals);
		FinishDiagnosticAverage(totals, 2);
		FitReportedDiagnosticTimeline(totals, 10.0f);

		REQUIRE(totals.size() == 6);
		CHECK(totals[3].Name == "presentation");
		CHECK(totals[4].Name == "worker");
		CHECK(totals[4].StartMilliseconds == Catch::Approx(1.0f));
		CHECK(totals[4].Milliseconds == Catch::Approx(3.0f));
		CHECK(totals[5].Name == "task");
		CHECK(totals[5].StartMilliseconds == Catch::Approx(1.0f));
		CHECK(totals[5].Milliseconds == Catch::Approx(3.0f));
	}

	SECTION("GPU reports keep their producer duration outside CPU timeline fitting") {
		using engine::core::ProfileCategory;
		std::vector spans{
			DiagnosticSpan{
				.Name = "submit", .Depth = 0, .Milliseconds = 10.0f, .Category = ProfileCategory::Render
			},
			DiagnosticSpan{
				.Name = "device query",
				.Depth = 1,
				.Parent = 0,
				.StartMilliseconds = 0.0f,
				.Milliseconds = 100.0f,
				.Category = ProfileCategory::Gpu,
				.Reported = true,
			},
		};

		FitReportedDiagnosticTimeline(spans, 10.0f);

		CHECK(spans[1].StartMilliseconds == 0.0f);
		CHECK(spans[1].Milliseconds == 100.0f);
	}
}

TEST_CASE("workers' lanes are drawn one below the other under the join", "[studio][diagnostics]") {
	using engine::core::ProfileCategory;
	using studio::DiagnosticTimeline;
	// Two workers under one join. The second one's world waits a moment in the middle.
	const std::vector<DiagnosticSpan> recorded{
		{.Name = "tick", .Depth = 0, .Milliseconds = 10.0f, .SelfMilliseconds = 2.0f},
		{.Name = "jobs.assigned", .Depth = 1, .Parent = 0, .StartMilliseconds = 1.0f, .Milliseconds = 8.0f},
		{.Name = "jobs.join.assigned",
		 .Depth = 2,
		 .Parent = 1,
		 .StartMilliseconds = 1.0f,
		 .Milliseconds = 8.0f,
		 .SelfMilliseconds = 8.0f,
		 .IdleMilliseconds = 8.0f,
		 .Category = ProfileCategory::Idle},
		{.Name = "worker 0",
		 .Depth = 2,
		 .Parent = 1,
		 .StartMilliseconds = 1.5f,
		 .Milliseconds = 3.0f,
		 .Reported = true,
		 .Summary = true},
		{.Name = "Reef",
		 .Depth = 3,
		 .Parent = 3,
		 .StartMilliseconds = 1.5f,
		 .Milliseconds = 3.0f,
		 .SelfMilliseconds = 1.0f,
		 .Reported = true,
		 .Summary = true},
		{.Name = "physics",
		 .Depth = 4,
		 .Parent = 4,
		 .StartMilliseconds = 2.5f,
		 .Milliseconds = 2.0f,
		 .SelfMilliseconds = 2.0f,
		 .Category = ProfileCategory::Physics,
		 .Reported = true},
		{.Name = "worker 1",
		 .Depth = 2,
		 .Parent = 1,
		 .StartMilliseconds = 2.0f,
		 .Milliseconds = 7.0f,
		 .Reported = true,
		 .Summary = true},
		{.Name = "Fur",
		 .Depth = 3,
		 .Parent = 6,
		 .StartMilliseconds = 2.0f,
		 .Milliseconds = 7.0f,
		 .SelfMilliseconds = 1.0f,
		 .Reported = true,
		 .Summary = true},
		{.Name = "physics",
		 .Depth = 4,
		 .Parent = 7,
		 .StartMilliseconds = 2.0f,
		 .Milliseconds = 4.0f,
		 .SelfMilliseconds = 4.0f,
		 .Category = ProfileCategory::Physics,
		 .Reported = true},
		{.Name = "script",
		 .Depth = 4,
		 .Parent = 7,
		 .StartMilliseconds = 7.0f,
		 .Milliseconds = 2.0f,
		 .SelfMilliseconds = 2.0f,
		 .Category = ProfileCategory::Script,
		 .Reported = true},
	};
	const auto checkInside = [](const std::vector<DiagnosticSpan> &spans) {
		for (size_t index = 0; index < spans.size(); index++) {
			INFO(spans[index].Name << " " << index);
			if (spans[index].Parent >= index) continue;
			const DiagnosticSpan &parent = spans[spans[index].Parent];
			CHECK(spans[index].StartMilliseconds >= parent.StartMilliseconds - 1.0e-4f);
			CHECK(
				spans[index].StartMilliseconds + spans[index].Milliseconds <=
				parent.StartMilliseconds + parent.Milliseconds + 1.0e-4f
			);
		}
	};
	// No row holds work of two workers, and the join is above them all.
	const auto checkRows = [](const std::vector<DiagnosticSpan> &spans) {
		std::vector<uint32_t> rows;
		LayoutDiagnosticRows(spans, rows);
		const auto isUnder = [&](uint32_t index, std::string_view name) {
			for (; index < spans.size(); index = spans[index].Parent)
				if (spans[index].Name == name) return true;
			return false;
		};
		uint32_t firstDeepest = 0, secondHighest = UINT32_MAX, join = 0;
		for (uint32_t index = 0; index < spans.size(); index++) {
			if (isUnder(index, "worker 0")) firstDeepest = std::max(firstDeepest, rows[index]);
			if (isUnder(index, "worker 1")) secondHighest = std::min(secondHighest, rows[index]);
			if (spans[index].Name == "jobs.join.assigned") join = rows[index];
		}
		CHECK(join < firstDeepest);
		CHECK(firstDeepest < secondHighest);
	};

	SECTION("a frame as it was recorded keeps every time") {
		std::vector<DiagnosticSpan> spans = recorded;
		FitReportedDiagnosticTimeline(spans, 10.0f);
		for (size_t index = 0; index < recorded.size(); index++) {
			INFO(recorded[index].Name);
			CHECK(spans[index].StartMilliseconds == recorded[index].StartMilliseconds);
			CHECK(spans[index].Milliseconds == recorded[index].Milliseconds);
		}
		AppendUnaccountedDiagnosticSpans(spans);
		// The gap in the second world is found like one on the frame's own thread, and
		// lanes do not hide what their dispatch or the join leaves open.
		const auto gap = std::ranges::find_if(spans, [](const DiagnosticSpan &span) {
			return span.Name == "unaccounted" && span.Parent == 7;
		});
		REQUIRE(gap != spans.end());
		CHECK(gap->StartMilliseconds == 6.0f);
		CHECK(gap->Milliseconds == 1.0f);
		CHECK(gap->Reported);
		checkInside(spans);
		checkRows(spans);
	}

	SECTION("a laid out window moves the lanes with their dispatch") {
		std::vector<DiagnosticSpan> spans = recorded;
		// Something before the dispatch is longer in the window than in the last frame.
		spans.insert(
			spans.begin() + 1, DiagnosticSpan{.Name = "before", .Depth = 1, .Parent = 0, .Milliseconds = 4.0f}
		);
		for (size_t index = 2; index < spans.size(); index++)
			if (spans[index].Parent > 0) spans[index].Parent++;
		// So is the second world's script, and the join a little shorter.
		spans[10].Milliseconds = 4.0f;
		spans[3].Milliseconds = 7.0f;
		const float whole = studio::NestDiagnosticTimeline(spans, 10.0f, DiagnosticTimeline::ByPlace);
		FitReportedDiagnosticTimeline(spans, whole);
		CHECK(spans[2].StartMilliseconds >= 4.0f);
		CHECK(spans[4].StartMilliseconds == Catch::Approx(spans[2].StartMilliseconds + 0.5f));
		CHECK(spans[7].StartMilliseconds == Catch::Approx(spans[2].StartMilliseconds + 1.0f));
		CHECK(spans[7].Milliseconds == Catch::Approx(8.0f));
		CHECK(spans[10].Milliseconds == Catch::Approx(4.0f));
		checkInside(spans);
		checkRows(spans);
	}

	SECTION("a category taken out closes up inside its lane alone") {
		studio::FrameGraphDisplay display;
		display.Spans = recorded;
		display.FrameMilliseconds = 10.0f;
		display.HiddenCategories = 1u << static_cast<uint32_t>(ProfileCategory::Physics);
		studio::BuildFrameGraphDisplay(display);
		const std::vector<DiagnosticSpan> &spans = display.DisplaySpans;
		const auto named = [&](std::string_view name) {
			return std::ranges::find(spans, name, &DiagnosticSpan::Name);
		};
		REQUIRE(named("script") != spans.end());
		CHECK(named("Fur")->StartMilliseconds == Catch::Approx(2.0f));
		CHECK(named("Fur")->Milliseconds == Catch::Approx(3.0f));
		CHECK(named("script")->Milliseconds == Catch::Approx(2.0f));
		CHECK(named("jobs.join.assigned")->Milliseconds == Catch::Approx(8.0f));
		checkInside(spans);
		checkRows(spans);
	}

	CHECK(
		studio::DescribeDiagnosticSpan("worker 3", ProfileCategory::Engine, true).find("worker thread") !=
		std::string_view::npos
	);
}

TEST_CASE("the timeline lays CPU, GPU and overlapping rows out in their lanes", "[studio][diagnostics]") {
	SECTION("CPU fine clipping bounds glyphs without per-label draw commands") {
		IMGUI_CHECKVERSION();
		ImGuiContext *previous = ImGui::GetCurrentContext();
		ImGuiContext *context = ImGui::CreateContext();
		struct ContextRestore {
			ImGuiContext *Handle;
			ImGuiContext *Previous;
			~ContextRestore() {
				ImGui::DestroyContext(Handle);
				ImGui::SetCurrentContext(Previous);
			}
		} restore{context, previous};
		ImGuiIO &io = ImGui::GetIO();
		io.DisplaySize = ImVec2(320.0f, 200.0f);
		io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
		io.DeltaTime = 1.0f / 60.0f;
		io.IniFilename = nullptr;
		io.Fonts->AddFontDefault();
		REQUIRE(io.Fonts->Build());
		ImGui::NewFrame();

		const ImVec2 windowClipMinimum(12.0f, 8.0f);
		const ImVec2 windowClipMaximum(210.0f, 150.0f);
		const ImVec2 labelClipMinimum(30.25f, 20.5f);
		const ImVec2 labelClipMaximum(82.75f, 48.125f);
		const ImVec2 textPosition(25.0f, 15.0f);
		constexpr ImU32 colour = IM_COL32(16, 18, 22, 235);
		constexpr char label[] = "timeline label geometry";

		ImDrawList pushedClip(ImGui::GetDrawListSharedData());
		pushedClip._ResetForNewFrame();
		pushedClip.PushClipRect(windowClipMinimum, windowClipMaximum, false);
		pushedClip.PushClipRect(labelClipMinimum, labelClipMaximum, true);
		pushedClip.AddText(textPosition, colour, label, label + sizeof(label) - 1);
		pushedClip.PopClipRect();
		pushedClip.PopClipRect();

		ImDrawList fineClip(ImGui::GetDrawListSharedData());
		fineClip._ResetForNewFrame();
		fineClip.PushClipRect(windowClipMinimum, windowClipMaximum, false);
		const ImVec4 fineClipRect(
			labelClipMinimum.x, labelClipMinimum.y, labelClipMaximum.x, labelClipMaximum.y
		);
		fineClip.AddText(
			nullptr, 0.0f, textPosition, colour, label, label + sizeof(label) - 1, 0.0f, &fineClipRect
		);

		REQUIRE(pushedClip.VtxBuffer.Size > 0);
		REQUIRE(fineClip.VtxBuffer.Size > 0);
		REQUIRE(pushedClip.IdxBuffer.Size > 0);
		REQUIRE(fineClip.IdxBuffer.Size > 0);
		REQUIRE(pushedClip.CmdBuffer.Size > fineClip.CmdBuffer.Size);
		REQUIRE(fineClip.CmdBuffer.Size == 1);
		const ImDrawCmd *textCommand = nullptr;
		for (const ImDrawCmd &command : pushedClip.CmdBuffer) {
			if (command.ElemCount > 0) {
				textCommand = &command;
				break;
			}
		}
		REQUIRE(textCommand != nullptr);
		CHECK(textCommand->ClipRect.x == labelClipMinimum.x);
		CHECK(textCommand->ClipRect.y == labelClipMinimum.y);
		CHECK(textCommand->ClipRect.z == labelClipMaximum.x);
		CHECK(textCommand->ClipRect.w == labelClipMaximum.y);
		CHECK(fineClip.CmdBuffer[0].ClipRect.x == windowClipMinimum.x);
		CHECK(fineClip.CmdBuffer[0].ClipRect.y == windowClipMinimum.y);
		CHECK(fineClip.CmdBuffer[0].ClipRect.z == windowClipMaximum.x);
		CHECK(fineClip.CmdBuffer[0].ClipRect.w == windowClipMaximum.y);
		for (const ImDrawVert &vertex : fineClip.VtxBuffer) {
			CHECK(vertex.pos.x >= labelClipMinimum.x);
			CHECK(vertex.pos.y >= labelClipMinimum.y);
			CHECK(vertex.pos.x <= labelClipMaximum.x);
			CHECK(vertex.pos.y <= labelClipMaximum.y);
		}
		ImGui::EndFrame();
	}

	SECTION("GPU rows start in their own lane below CPU hierarchy") {
		using engine::core::ProfileCategory;
		const std::array spans{
			DiagnosticSpan{.Name = "root", .Depth = 0},
			DiagnosticSpan{.Name = "phase", .Depth = 1, .Parent = 0},
			DiagnosticSpan{.Name = "submit", .Depth = 2, .Parent = 1},
			DiagnosticSpan{
				.Name = "query one",
				.Depth = 3,
				.Parent = 2,
				.Milliseconds = 3.0f,
				.Category = ProfileCategory::Gpu
			},
			DiagnosticSpan{
				.Name = "query two",
				.Depth = 3,
				.Parent = 2,
				.Milliseconds = 2.0f,
				.Category = ProfileCategory::Gpu
			},
			DiagnosticSpan{
				.Name = "query detail",
				.Depth = 4,
				.Parent = 3,
				.StartMilliseconds = 3.0f,
				.Milliseconds = 1.0f,
				.Category = ProfileCategory::Gpu
			},
		};

		std::vector<uint32_t> rows;
		CHECK(LayoutDiagnosticRows(spans, rows) == 3);
		CHECK(rows[3] == 0);
		CHECK(rows[4] == 1);
		CHECK(rows[5] == rows[3] + 1);
	}

	SECTION("overlapping display intervals get separate rows below their parents") {
		const std::array spans{
			DiagnosticSpan{.Name = "first", .Depth = 0, .StartMilliseconds = 0.0f, .Milliseconds = 5.0f},
			DiagnosticSpan{.Name = "overlap", .Depth = 0, .StartMilliseconds = 2.0f, .Milliseconds = 2.0f},
			DiagnosticSpan{
				.Name = "child", .Depth = 1, .Parent = 0, .StartMilliseconds = 1.0f, .Milliseconds = 1.0f
			},
			DiagnosticSpan{.Name = "grandchild", .Depth = 2, .Parent = 2, .Milliseconds = 1.0f},
		};

		std::vector<uint32_t> rows;
		const uint32_t count = LayoutDiagnosticRows(spans, rows);

		REQUIRE(rows.size() == spans.size());
		CHECK(rows[0] != rows[1]);
		CHECK(rows[2] == rows[0] + 1);
		CHECK(rows[3] == rows[2] + 1);
		CHECK(count == 3);
	}

	SECTION("parallel summaries keep every branch on the same depth grid") {
		const std::array spans{
			DiagnosticSpan{
				.Name = "application", .Depth = 0, .Parent = FrameGraph::NO_PARENT, .Milliseconds = 5.0f
			},
			DiagnosticSpan{.Name = "simulation", .Depth = 1, .Parent = 0, .Milliseconds = 5.0f},
			DiagnosticSpan{
				.Name = "workers", .Depth = 2, .Parent = 1, .Milliseconds = 8.0f, .Reported = true
			},
			DiagnosticSpan{.Name = "measured wait", .Depth = 2, .Parent = 1, .Milliseconds = 5.0f},
			DiagnosticSpan{
				.Name = "left world", .Depth = 3, .Parent = 2, .Milliseconds = 4.0f, .Reported = true
			},
			DiagnosticSpan{
				.Name = "right world", .Depth = 3, .Parent = 2, .Milliseconds = 4.0f, .Reported = true
			},
			DiagnosticSpan{.Name = "system", .Depth = 4, .Parent = 4, .Milliseconds = 1.0f, .Reported = true},
		};

		std::vector<uint32_t> rows;
		const uint32_t count = LayoutDiagnosticRows(spans, rows);

		REQUIRE(rows.size() == spans.size());
		CHECK(rows == std::vector<uint32_t>{0, 1, 2, 3, 4, 5, 6});
		CHECK(count == 7);
	}
}

TEST_CASE("unaccounted spans fill measured gaps without inventing time", "[studio][diagnostics]") {
	SECTION("unaccounted spans fill gaps between direct children") {
		std::vector spans{
			DiagnosticSpan{
				.Name = "Application",
				.Depth = 0,
				.StartMilliseconds = 0.0f,
				.Milliseconds = 10.0f,
				.SelfMilliseconds = 6.0f,
			},
			DiagnosticSpan{
				.Name = "first",
				.Depth = 1,
				.Parent = 0,
				.StartMilliseconds = 1.0f,
				.Milliseconds = 2.0f,
			},
			DiagnosticSpan{
				.Name = "second",
				.Depth = 1,
				.Parent = 0,
				.StartMilliseconds = 5.0f,
				.Milliseconds = 2.0f,
			},
		};

		AppendUnaccountedDiagnosticSpans(spans);

		REQUIRE(spans.size() == 6);
		CHECK(spans[3].Name == "unaccounted");
		CHECK(spans[3].StartMilliseconds == 0.0f);
		CHECK(spans[3].Milliseconds == 1.0f);
		CHECK(spans[4].StartMilliseconds == 3.0f);
		CHECK(spans[4].Milliseconds == 2.0f);
		CHECK(spans[5].StartMilliseconds == 7.0f);
		CHECK(spans[5].Milliseconds == 3.0f);
		CHECK(spans[3].Parent == 0);
		CHECK(spans[3].Depth == 1);
	}

	SECTION("unaccounted spans merge overlapping child coverage") {
		std::vector spans{
			DiagnosticSpan{
				.Name = "Application", .Depth = 0, .StartMilliseconds = 2.0f, .Milliseconds = 8.0f
			},
			DiagnosticSpan{
				.Name = "first",
				.Depth = 1,
				.Parent = 0,
				.StartMilliseconds = 1.0f,
				.Milliseconds = 6.0f,
			},
			DiagnosticSpan{
				.Name = "overlap",
				.Depth = 1,
				.Parent = 0,
				.StartMilliseconds = 5.0f,
				.Milliseconds = 7.0f,
			},
		};

		AppendUnaccountedDiagnosticSpans(spans);

		CHECK(spans.size() == 3);
	}

	SECTION("reported worker time does not conceal measured parent gaps") {
		std::vector spans{
			DiagnosticSpan{.Name = "Universe::Tick", .Depth = 0, .Milliseconds = 2.0f},
			DiagnosticSpan{
				.Name = "barrier",
				.Depth = 1,
				.Parent = 0,
				.Milliseconds = 0.5f,
			},
			DiagnosticSpan{
				.Name = "worlds (pinned workers)",
				.Depth = 1,
				.Parent = 0,
				.Milliseconds = 8.0f,
				.Reported = true,
			},
		};
		spans[0].SelfMilliseconds = 1.5f;

		AppendUnaccountedDiagnosticSpans(spans);

		REQUIRE(spans.size() == 4);
		CHECK(spans[3].Name == "unaccounted");
		CHECK(spans[3].Parent == 0);
		CHECK(spans[3].StartMilliseconds == 0.5f);
		CHECK(spans[3].Milliseconds == 1.5f);
	}

	SECTION("averaged sparse gaps are capped by measured self time") {
		std::vector spans{
			DiagnosticSpan{
				.Name = "ecs.systems",
				.Depth = 0,
				.Milliseconds = 0.30f,
				.SelfMilliseconds = 0.012f,
			},
			DiagnosticSpan{
				.Name = "pre-simulation",
				.Depth = 1,
				.Parent = 0,
				.StartMilliseconds = 0.01f,
				.Milliseconds = 0.04f,
			},
			DiagnosticSpan{
				.Name = "simulation",
				.Depth = 1,
				.Parent = 0,
				.StartMilliseconds = 0.20f,
				.Milliseconds = 0.08f,
			},
		};

		AppendUnaccountedDiagnosticSpans(spans);

		float unaccounted = 0.0f;
		for (const DiagnosticSpan &span : spans) {
			if (span.Name == "unaccounted" && span.Parent == 0) {
				unaccounted += span.Milliseconds;
			}
		}
		CHECK(unaccounted == Catch::Approx(0.012f));
	}

	SECTION("reported summaries do not invent unaccounted worker time") {
		std::vector spans{
			DiagnosticSpan{.Name = "workers", .Depth = 0, .Milliseconds = 8.0f, .Reported = true},
			DiagnosticSpan{
				.Name = "world",
				.Depth = 1,
				.Parent = 0,
				.Milliseconds = 8.0f,
				.Reported = true,
			},
		};

		AppendUnaccountedDiagnosticSpans(spans);

		CHECK(spans.size() == 2);
	}
}

namespace {
	constexpr uint32_t Bit(engine::core::ProfileCategory category) {
		return 1u << static_cast<uint32_t>(category);
	}

	DiagnosticSpan Measured(
		std::string name,
		uint32_t depth,
		uint32_t parent,
		float start,
		float duration,
		float self,
		engine::core::ProfileCategory category
	) {
		DiagnosticSpan span;
		span.Name = std::move(name);
		span.Depth = depth;
		span.Parent = parent;
		span.StartMilliseconds = start;
		span.Milliseconds = duration;
		span.SelfMilliseconds = self;
		span.Category = category;
		return span;
	}
}

TEST_CASE("hiding a category takes its time out of the frame and closes the gap", "[studio][diagnostics]") {
	using engine::core::ProfileCategory;
	// frame 0..10: gui 1..5 around a script at 2..3, then render at 6..8.
	std::vector<DiagnosticSpan> spans{
		Measured("frame", 0, FrameGraph::NO_PARENT, 0, 10, 4, ProfileCategory::Engine),
		Measured("gui", 1, 0, 1, 4, 3, ProfileCategory::Interface),
		Measured("handler", 2, 1, 2, 1, 1, ProfileCategory::Script),
		Measured("draw", 1, 0, 6, 2, 2, ProfileCategory::Render),
	};
	std::vector<DiagnosticSpan> kept;

	SECTION("measured work") {
		const studio::HiddenTime lost =
			studio::HideDiagnosticCategories(spans, Bit(ProfileCategory::Interface), kept);
		CHECK(lost.Milliseconds == Catch::Approx(3));
		REQUIRE(kept.size() == 3);
		CHECK(kept[0].Milliseconds == Catch::Approx(7));
		CHECK(kept[1].Name == "handler");
		CHECK(kept[1].Parent == 0);
		CHECK(kept[1].Depth == 1);
		CHECK(kept[1].StartMilliseconds == Catch::Approx(1));
		CHECK(kept[1].Milliseconds == Catch::Approx(1));
		CHECK(kept[2].StartMilliseconds == Catch::Approx(3));
	}
	SECTION("waiting") {
		spans[3].Category = ProfileCategory::Idle;
		spans[0].IdleMilliseconds = spans[3].IdleMilliseconds = 2;
		const studio::HiddenTime lost =
			studio::HideDiagnosticCategories(spans, Bit(ProfileCategory::Idle), kept);
		CHECK(lost.Milliseconds == Catch::Approx(2));
		CHECK(lost.IdleMilliseconds == Catch::Approx(2));
		CHECK(kept[0].IdleMilliseconds == Catch::Approx(0));
	}
	SECTION("a worker's work, which its parent only waited beside") {
		DiagnosticSpan worker = Measured("cloth", 1, 0, 0, 9, 9, ProfileCategory::Cloth);
		worker.Reported = true;
		spans.push_back(worker);
		const studio::HiddenTime lost =
			studio::HideDiagnosticCategories(spans, Bit(ProfileCategory::Cloth), kept);
		CHECK(lost.Milliseconds == 0);
		REQUIRE(kept.size() == 4);
		CHECK(kept[0].Milliseconds == Catch::Approx(10));
	}

	studio::FrameGraphDisplay display;
	display.Spans = spans;
	display.FrameMilliseconds = 11;
	display.HiddenCategories = Bit(ProfileCategory::Interface) | Bit(ProfileCategory::Script);
	studio::BuildFrameGraphDisplay(display);
	CHECK(display.ShownFrameMilliseconds() == Catch::Approx(7));
	// The switches still say what each hidden system costs.
	CHECK(
		display.Categories[static_cast<size_t>(ProfileCategory::Interface)].SelfMilliseconds ==
		Catch::Approx(3)
	);
}

TEST_CASE("the frame graph shows one bar to a system or all that is inside", "[studio][diagnostics]") {
	using engine::core::ProfileCategory;
	constexpr uint32_t ROOT = FrameGraph::NO_PARENT;
	studio::FrameGraphDisplay display;
	display.FrameMilliseconds = 12;
	display.Spans = {
		Measured("tick", 0, ROOT, 0, 10, 1, ProfileCategory::Simulation),
		Measured("ecs.systems", 1, 0, 1, 9, 0, ProfileCategory::ECS),
		Measured("Simulation", 2, 1, 1, 9, 1, ProfileCategory::ECS),
		Measured("Physics", 3, 2, 1, 8, 1, ProfileCategory::Physics),
		Measured("solver", 4, 3, 2, 7, 4, ProfileCategory::Physics),
		Measured("contacts", 5, 4, 2, 3, 3, ProfileCategory::Physics),
	};
	studio::BuildFrameGraphDisplay(display);
	CHECK(display.Selected().size() == 6);

	display.Precise = false;
	studio::BuildFrameGraphDisplay(display);
	REQUIRE(display.Selected().size() == 4);
	const DiagnosticSpan &physics = display.Selected().back();
	CHECK(physics.Name == "Physics");
	CHECK(physics.Milliseconds == Catch::Approx(8));
	CHECK(physics.SelfMilliseconds == Catch::Approx(8));
	// What was left out on purpose is not drawn as work nobody marked.
	CHECK(display.DisplaySpans.size() == 4);
	CHECK(display.DisplayRows == 4);
	// The reading is whole, so the switch goes back without another frame.
	CHECK(display.Spans.size() == 6);

	// Hidden work inside a system is not in its bar.
	display.Spans[5].Category = ProfileCategory::Script;
	display.HiddenCategories = Bit(ProfileCategory::Script);
	studio::BuildFrameGraphDisplay(display);
	REQUIRE(display.Selected().size() == 4);
	CHECK(display.Selected().back().Milliseconds == Catch::Approx(5));
	CHECK(display.Selected().back().SelfMilliseconds == Catch::Approx(5));
}

namespace {
	// What holds for a tree drawn from figures of several frames.
	void CheckNested(const std::vector<DiagnosticSpan> &spans, float whole) {
		for (size_t index = 0; index < spans.size(); index++) {
			const DiagnosticSpan &span = spans[index];
			INFO(span.Name << " " << index);
			const float end = span.StartMilliseconds + span.Milliseconds;
			if (span.Parent < index) {
				const DiagnosticSpan &parent = spans[span.Parent];
				CHECK(span.StartMilliseconds >= parent.StartMilliseconds - 0.0001f);
				CHECK(end <= parent.StartMilliseconds + parent.Milliseconds + 0.0001f);
			} else {
				CHECK(span.StartMilliseconds >= 0.0f);
				CHECK(end <= whole + 0.0001f);
			}
			if (span.Reported) continue;
			for (size_t other = index + 1; other < spans.size(); other++) {
				if (spans[other].Parent != span.Parent || spans[other].Reported) continue;
				const float otherEnd = spans[other].StartMilliseconds + spans[other].Milliseconds;
				CHECK(
					(spans[other].StartMilliseconds >= end - 0.0001f ||
					 otherEnd <= span.StartMilliseconds + 0.0001f)
				);
			}
		}
	}
}

TEST_CASE("figures of several frames are drawn as one tree", "[studio][diagnostics]") {
	using engine::core::ProfileCategory;
	using studio::DiagnosticTimeline;
	constexpr uint32_t ROOT = FrameGraph::NO_PARENT;
	// Each figure from its own frame: the children of `tick` cost more than it does,
	// their starts overlap, and so do those of the children of `shores`.
	const std::vector<DiagnosticSpan> picked{
		Measured("tick", 0, ROOT, 0, 6, 1, ProfileCategory::Simulation),
		Measured("physics", 1, 0, 0.5f, 4, 4, ProfileCategory::Physics),
		Measured("shores", 1, 0, 2, 5, 0.5f, ProfileCategory::Weather),
		Measured("trace", 2, 2, 2.2f, 3, 3, ProfileCategory::Weather),
		Measured("mask", 2, 2, 2.5f, 1.5f, 1.5f, ProfileCategory::Weather),
		Measured("draw", 0, ROOT, 5, 3, 0, ProfileCategory::Render),
		Measured("clouds", 1, 5, 5, 1, 1, ProfileCategory::Render),
		Measured("fog", 1, 5, 5.2f, 2, 2, ProfileCategory::Render),
	};

	SECTION("children stay inside a parent as wide as they are, one row for each depth") {
		for (const DiagnosticTimeline timeline : {DiagnosticTimeline::ByPlace, DiagnosticTimeline::ByStart}) {
			studio::FrameGraphDisplay display;
			display.Spans = picked;
			display.FrameMilliseconds = 9;
			display.Timeline = timeline;
			studio::BuildFrameGraphDisplay(display);

			CHECK(display.TimelineMilliseconds == Catch::Approx(12));
			CheckNested(display.DisplaySpans, display.TimelineMilliseconds);
			REQUIRE(display.Rows.size() == display.DisplaySpans.size());
			for (size_t index = 0; index < display.Rows.size(); index++)
				CHECK(display.Rows[index] == display.DisplaySpans[index].Depth);
			CHECK(display.DisplayRows == 3);
			CHECK_FALSE(display.Flame.HasOverlap);
			CHECK(display.DisplaySpans[0].Milliseconds == Catch::Approx(9));
			for (const size_t index : {size_t{1}, size_t{2}, size_t{3}, size_t{4}, size_t{6}, size_t{7}})
				CHECK(display.DisplaySpans[index].Milliseconds == Catch::Approx(picked[index].Milliseconds));
			// The table keeps the figures.
			CHECK(display.Selected()[0].Milliseconds == 6);
		}
	}
	SECTION("a change of cost does not change the order") {
		for (const float cost : {0.1f, 1.0f, 8.0f, 0.0f}) {
			std::vector<DiagnosticSpan> spans = picked;
			spans[1].Milliseconds = cost;
			spans[7].StartMilliseconds = 0.0f;
			const float whole = studio::NestDiagnosticTimeline(spans, 9, DiagnosticTimeline::ByPlace);
			CheckNested(spans, whole);
			CHECK(spans[1].StartMilliseconds <= spans[2].StartMilliseconds);
			CHECK(spans[3].StartMilliseconds < spans[4].StartMilliseconds);
			CHECK(spans[6].StartMilliseconds < spans[7].StartMilliseconds);
		}
	}
	SECTION("a span keeps its place where there is room") {
		std::vector<DiagnosticSpan> spans{
			Measured("tick", 0, ROOT, 1, 8, 5, ProfileCategory::Simulation),
			Measured("late", 1, 0, 6, 2, 2, ProfileCategory::Physics),
		};
		CHECK(studio::NestDiagnosticTimeline(spans, 10, DiagnosticTimeline::ByPlace) == 10);
		CHECK(spans[0].StartMilliseconds == 1);
		CHECK(spans[0].Milliseconds == 8);
		CHECK(spans[1].StartMilliseconds == 6);
	}
	SECTION("a mean puts a span that ran late in the list where it began") {
		std::vector<DiagnosticSpan> spans{
			Measured("tick", 0, ROOT, 0, 8, 0, ProfileCategory::Simulation),
			Measured("last", 1, 0, 5, 3, 3, ProfileCategory::Physics),
			Measured("seldom", 1, 0, 1, 1, 1, ProfileCategory::Physics),
		};
		const float whole = studio::NestDiagnosticTimeline(spans, 8, DiagnosticTimeline::ByStart);
		CheckNested(spans, whole);
		CHECK(spans[2].StartMilliseconds == 1);
		CHECK(spans[1].StartMilliseconds == 5);
	}
	SECTION("the sampler asks for it in the modes that mix frames, and in no other") {
		studio::FrameGraphSampler sampler;
		studio::FrameGraphDisplay shown;
		bool dirty = false;
		std::optional<engine::core::FrameTriggerHit> fired;
		double now = 1.0;
		for (const auto &[mode, timeline] :
			 {std::pair{DiagnosticAggregation::RecentMaximum, DiagnosticTimeline::ByPlace},
			  std::pair{DiagnosticAggregation::Average, DiagnosticTimeline::ByStart},
			  std::pair{DiagnosticAggregation::Latest, DiagnosticTimeline::Measured}}) {
			sampler.Configure({.Active = true, .Interval = 0.5, .Mode = mode});
			for (int frame = 0; frame < 10; frame++) {
				// The two halves of a frame trade their cost.
				const float first = frame % 2 == 0 ? 7.0f : 1.0f;
				const std::array spans{
					FrameSpan{.Name = "frame", .Parent = ROOT, .Milliseconds = 8},
					FrameSpan{.Name = "one", .Depth = 1, .Parent = 0, .Milliseconds = first},
					FrameSpan{
						.Name = "two",
						.Depth = 1,
						.Parent = 0,
						.StartMilliseconds = first,
						.Milliseconds = 8 - first
					},
				};
				sampler.Add({.Spans = spans, .Counts = {}, .Seconds = now += 1.0, .Milliseconds = 8});
			}
			REQUIRE(sampler.Take(shown, dirty, fired));
			CHECK(shown.Timeline == timeline);
			CheckNested(shown.DisplaySpans, shown.TimelineMilliseconds);
			CHECK(shown.DisplayRows == 2);
			CHECK(
				shown.TimelineMilliseconds ==
				Catch::Approx(mode == DiagnosticAggregation::RecentMaximum ? 14 : 8)
			);
		}
	}
	SECTION("passes that meet at a rounded moment share a row") {
		const float seam = 1.2345678f;
		const std::array spans{
			Measured("gpu frame", 0, ROOT, 0, 4, 0, ProfileCategory::Render),
			Measured("gpu clouds-compute", 1, 0, 0, std::nextafter(seam, 2.0f), 0, ProfileCategory::Render),
			Measured("gpu fog", 1, 0, seam, 1, 0, ProfileCategory::Render),
			Measured("gpu async", 1, 0, 2, 1, 0, ProfileCategory::Render),
		};
		std::vector<uint32_t> rows;
		LayoutDiagnosticRows(spans, rows);
		CHECK(rows == std::vector<uint32_t>{0, 1, 1, 2});
	}
}

TEST_CASE("lost time and helping threads are named for what they are", "[studio][diagnostics]") {
	using engine::core::ProfileCategory;
	constexpr uint32_t ROOT = FrameGraph::NO_PARENT;
	const auto total = [](const std::vector<DiagnosticSpan> &spans, std::string_view name) {
		float milliseconds = 0.0f;
		for (const DiagnosticSpan &span : spans)
			if (span.Name == name) milliseconds += span.Milliseconds;
		return milliseconds;
	};

	SECTION("dropped spans are apart from what nobody marked") {
		std::vector<DiagnosticSpan> spans{
			Measured("script", 0, ROOT, 0, 10, 6, ProfileCategory::Script),
			Measured("call", 1, 0, 1, 4, 4, ProfileCategory::Script),
			Measured("deep", 0, ROOT, 10, 3, 3, ProfileCategory::Script),
		};
		spans[0].DroppedMilliseconds = 4;
		spans[2].DroppedMilliseconds = 2;
		AppendUnaccountedDiagnosticSpans(spans);
		CHECK(total(spans, "unaccounted") == Catch::Approx(2));
		CHECK(total(spans, "dropped spans") == Catch::Approx(6));
		CheckNested(spans, 13);
		CHECK(
			DescribeDiagnosticSpan("dropped spans", ProfileCategory::Engine, false) !=
			DescribeDiagnosticSpan("unaccounted", ProfileCategory::Engine, false)
		);
	}
	SECTION("helpers lie under the loop they helped and say what it was") {
		// The parent's own code is wider than the loop, which is where the helpers
		// used to be put, with the parent's unaccounted time under them.
		std::vector<DiagnosticSpan> spans{
			Measured("water.shores", 0, ROOT, 0, 10, 7, ProfileCategory::Weather),
			Measured("jobs.drain", 1, 0, 1, 2, 2, ProfileCategory::Weather),
			Measured("jobs.join", 1, 0, 3, 1, 1, ProfileCategory::Idle),
			Measured("jobs.helpers", 1, 0, 4, 20, 20, ProfileCategory::Weather),
		};
		spans[3].Reported = true;
		std::string storage;
		CHECK(studio::LabelDiagnosticSpan(spans, 3, storage) == "jobs.helpers: water.shores");
		CHECK(studio::LabelDiagnosticSpan(spans, 1, storage) == "jobs.drain");

		studio::FrameGraphDisplay display;
		display.Spans = spans;
		display.FrameMilliseconds = 10;
		studio::BuildFrameGraphDisplay(display);
		CHECK(display.DisplaySpans[3].StartMilliseconds == Catch::Approx(1));
		CHECK(display.DisplaySpans[3].Milliseconds == Catch::Approx(3));
		CHECK(display.Selected()[3].Milliseconds == 20);
		CHECK(display.Rows[1] == 1);
		CHECK(display.Rows[2] == 1);
		CHECK(display.Rows[3] == 2);
		CHECK(total(display.DisplaySpans, "unaccounted") == Catch::Approx(7));
		for (size_t index = spans.size(); index < display.DisplaySpans.size(); index++)
			CHECK(display.Rows[index] == 1);
	}
}

TEST_CASE("the sampler builds readings from finished frames", "[studio][diagnostics]") {
	using engine::core::AnalysedFrame;
	using engine::core::FrameCount;
	using engine::core::ProfileCategory;
	studio::FrameGraphSampler sampler;
	studio::FrameGraphSampler::Controls controls{
		.Active = true, .Interval = 1.0, .Mode = DiagnosticAggregation::Average
	};
	studio::FrameGraphDisplay shown;
	bool dirty = false;
	std::optional<engine::core::FrameTriggerHit> fired;

	const auto add =
		[&](double seconds, float milliseconds, const engine::core::FrameTriggerHit *hit = nullptr) {
			const FrameSpan span{
				.Name = "work",
				.Parent = FrameGraph::NO_PARENT,
				.Milliseconds = milliseconds,
				.SelfMilliseconds = milliseconds,
				.Category = ProfileCategory::Cloth
			};
			const FrameCount count{"cloths", ProfileCategory::Cloth, milliseconds};
			sampler.Add(
				{.Spans = {&span, 1},
				 .Counts = {&count, 1},
				 .Seconds = seconds,
				 .Milliseconds = milliseconds,
				 .Hit = hit}
			);
		};

	SECTION("an average covers every frame of its interval") {
		sampler.Configure(controls);
		sampler.Restart(false);
		add(10.0, 2);
		add(10.5, 4);
		CHECK_FALSE(sampler.Take(shown, dirty, fired));
		add(11.0, 6);
		REQUIRE(sampler.Take(shown, dirty, fired));
		CHECK(shown.PublishedFrames == 3);
		CHECK(shown.FrameMilliseconds == Catch::Approx(4));
		REQUIRE(shown.Spans.size() == 1);
		CHECK(shown.Spans[0].Milliseconds == Catch::Approx(4));
		REQUIRE(shown.Counts.size() == 1);
		CHECK(shown.Counts[0].Value == Catch::Approx(4));
		CHECK_FALSE(dirty);
		CHECK_FALSE(sampler.Take(shown, dirty, fired));
	}
	SECTION("a worst-frame window keeps the slowest") {
		controls.Mode = DiagnosticAggregation::Maximum;
		sampler.Configure(controls);
		sampler.Restart(false);
		add(10.0, 2);
		add(10.5, 9);
		add(11.0, 3);
		REQUIRE(sampler.Take(shown, dirty, fired));
		CHECK(shown.FrameMilliseconds == Catch::Approx(9));
	}
	SECTION("the last ten frames give q50, q90 and max at any interval") {
		controls.Interval = 0.0;
		const std::pair<DiagnosticAggregation, float> wanted[]{
			{DiagnosticAggregation::RecentMedian, 7},
			{DiagnosticAggregation::RecentNinetieth, 11},
			{DiagnosticAggregation::RecentMaximum, 12},
		};
		double now = 10.0;
		for (const auto &[mode, milliseconds] : wanted) {
			controls.Mode = mode;
			sampler.Configure(controls);
			for (int frame = 1; frame <= 12; frame++)
				add(now += 1.0, static_cast<float>(frame));
			REQUIRE(sampler.Take(shown, dirty, fired));
			CHECK(shown.PublishedFrames == 10);
			CHECK(shown.FrameMilliseconds == milliseconds);
			REQUIRE(shown.Spans.size() == 1);
			CHECK(shown.Spans[0].Name == "work");
			CHECK(shown.Spans[0].Milliseconds == milliseconds);
			REQUIRE(shown.Counts.size() == 1);
			CHECK(shown.Counts[0].Value == milliseconds);
		}

		// No more often than the panel can use.
		add(now += studio::FrameGraphSampler::RECENT_INTERVAL / 2, 1);
		CHECK_FALSE(sampler.Take(shown, dirty, fired));

		// A pause keeps them, and starting again does not mix two runs.
		controls.Active = false;
		sampler.Configure(controls);
		add(now += 1.0, 90);
		REQUIRE(sampler.ReadRecent(engine::core::FrameStatistic::Raw, shown));
		CHECK(shown.FrameMilliseconds == 1);
		REQUIRE(sampler.ReadRecent(engine::core::FrameStatistic::Maximum, shown));
		CHECK(shown.FrameMilliseconds == 12);
		CHECK(sampler.CopyRecent().Frames() == 10);
		sampler.Restart(true);
		CHECK_FALSE(sampler.ReadRecent(engine::core::FrameStatistic::Raw, shown));
	}
	SECTION("a mode and the statistic it shows name each other") {
		using engine::core::FrameStatistic;
		for (const FrameStatistic statistic :
			 {FrameStatistic::Raw,
			  FrameStatistic::Median,
			  FrameStatistic::Ninetieth,
			  FrameStatistic::Maximum})
			CHECK(studio::RecentStatisticOf(studio::ModeShowing(statistic)) == statistic);
		CHECK(studio::RecentStatisticOf(DiagnosticAggregation::Average) == FrameStatistic::Raw);
		CHECK(studio::RecentStatisticOf(DiagnosticAggregation::Maximum) == FrameStatistic::Raw);
	}
	SECTION("a frame that met a rule is shown alone and stops the sampling") {
		sampler.Configure(controls);
		sampler.Restart(false);
		add(10.0, 2);
		const engine::core::FrameTriggerHit hit{.Reading = 20.0f, .Subject = "work"};
		add(10.1, 20, &hit);
		add(12.0, 1);
		REQUIRE(sampler.Take(shown, dirty, fired));
		REQUIRE(fired.has_value());
		CHECK(fired->Subject == "work");
		CHECK(shown.FrameMilliseconds == Catch::Approx(20));
		CHECK_FALSE(sampler.Take(shown, dirty, fired));
	}
	SECTION("a reading built under old filters asks to be built again") {
		sampler.Configure(controls);
		add(10.0, 2);
		shown.HiddenCategories = Bit(ProfileCategory::Cloth);
		REQUIRE(sampler.Take(shown, dirty, fired));
		CHECK(dirty);
		CHECK(shown.HiddenCategories == Bit(ProfileCategory::Cloth));

		// So does one built with everything in it, after the panel went over to systems.
		shown.HiddenCategories = 0;
		sampler.Restart(true);
		add(11.0, 2);
		shown.Precise = false;
		REQUIRE(sampler.Take(shown, dirty, fired));
		CHECK(dirty);
		CHECK_FALSE(shown.Precise);
	}
}
