#include "RenderPipelineFrames.hpp"

#include "RenderPipelineDocumentAdapter.hpp"

#include <engine/graph/PipelineDocument.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <initializer_list>
#include <vector>

TEST_SUITE_ID("studio.renderpipelineframes")
TEST_DEPENDS("engine.render.pipelinerecords")

using namespace engine;
using render::RenderBoundary;
using render::RenderField;
using render::RenderNodeRecord;

namespace {
	RenderNodeRecord Record(
		RenderBoundary boundary, const char *name, uint64_t frame, double milliseconds, const char *pipeline
	) {
		static uint64_t sequence = 0;
		RenderNodeRecord record;
		record.Boundary = boundary;
		record.Name = core::Name(name);
		record.Source.Sequence = ++sequence;
		record.Source.Frame = frame;
		record.Source.Pipeline = core::Name(pipeline);
		if (boundary == RenderBoundary::PassGpu)
			record.GpuMilliseconds = milliseconds;
		else
			record.CpuMilliseconds = milliseconds;
		return record;
	}

	// The captures one view of `frame` drew, by depth.
	render::RenderStageRecord
	Captures(uint64_t frame, const char *pipeline, std::initializer_list<std::array<uint64_t, 2>> levels) {
		static uint64_t sequence = 0;
		render::RenderStageRecord record;
		record.Boundary = RenderBoundary::SurfaceCapture;
		record.Source.Sequence = ++sequence;
		record.Source.Frame = frame;
		record.Source.Pipeline = core::Name(pipeline);
		// A record finds a counter's slot itself, so ask it which one answers.
		const auto set = [&](render::RenderCounter counter, uint64_t value) {
			render::RenderStageRecord probe;
			probe.Boundary = record.Boundary;
			for (size_t slot = 0; slot < render::RENDER_COUNTERS_PER_BOUNDARY; ++slot) {
				probe.Counted = uint64_t{1} << slot;
				if (!probe.Count(counter)) continue;
				record.Counted |= probe.Counted;
				record.Counts[slot] = value;
				return;
			}
			FAIL("no slot for a capture counter");
		};
		size_t level = 0;
		for (const auto &[views, pixels] : levels) {
			const auto from = [&](render::RenderCounter first) {
				return static_cast<render::RenderCounter>(static_cast<size_t>(first) + level);
			};
			set(from(render::RenderCounter::SurfaceCapturesDepth1), views);
			set(from(render::RenderCounter::SurfacePixelsDepth1), pixels);
			++level;
		}
		return record;
	}
}

TEST_CASE("pipeline panels show one pipeline's last frame and its late device times", "[studio][hooks]") {
	render::Renderer renderer;
	studio::RenderPipelineFrames frames(renderer);

	CHECK_FALSE(RenderHooks(renderer).Has(core::HookFamily::Render));
	frames.Read(core::Name("shown"));
	CHECK(RenderHooks(renderer).AskedBy(core::HookConsumer::Panel).Has(core::HookFamily::Render));

	frames.Add(
		std::array{
			Record(RenderBoundary::Node, "shadow-node", 1, 9, "shown"),
			Record(RenderBoundary::Node, "shadow-node", 2, 1, "shown"),
			Record(RenderBoundary::Pass, "shadow", 2, 7, "shown"),
			Record(RenderBoundary::Node, "other-node", 2, 5, "hidden"),
			// Two views run the node twice in one frame.
			Record(RenderBoundary::Node, "shadow-node", 2, 2, "shown"),
			Record(RenderBoundary::PassGpu, "shadow", 1, .25, "shown"),
			Record(RenderBoundary::PassGpu, "shadow", 1, .5, "shown"),
			Record(RenderBoundary::PassGpu, "shadow", 1, 8, "hidden"),
		}
	);
	REQUIRE(frames.Nodes().size() == 2);
	CHECK(frames.Nodes()[1].CpuMilliseconds == 2);

	graph::ProfilePass pass;
	pass.Name = core::Name("shadow-node");
	pass.Kind = core::Name("shadow");
	frames.Time(pass);
	CHECK(pass.Wall == 3000);
	CHECK(pass.Elapsed == 750);

	graph::ProfilePass untimed;
	untimed.Name = core::Name("bloom-node");
	untimed.Kind = core::Name("bloom");
	frames.Time(untimed);
	CHECK(untimed.Wall == 0);
	CHECK(untimed.Elapsed == 0);

	// An older frame's device times never replace a newer frame's.
	frames.Add(
		std::array{
			Record(RenderBoundary::PassGpu, "shadow", 3, .125, "shown"),
			Record(RenderBoundary::PassGpu, "shadow", 2, 4, "shown"),
		}
	);
	pass = {.Name = core::Name("shadow-node"), .Kind = core::Name("shadow")};
	frames.Time(pass);
	CHECK(pass.Elapsed == 125);

	// The family stays on while a panel reads each pass, and goes off after one that did not.
	frames.EndPanels();
	CHECK(RenderHooks(renderer).Has(core::HookFamily::Render));
	frames.EndPanels();
	CHECK_FALSE(RenderHooks(renderer).Has(core::HookFamily::Render));
	CHECK(frames.Nodes().empty());

	frames.Read(core::Name("shown"));
	frames.Add(std::array{Record(RenderBoundary::Node, "shadow-node", 4, 1, "shown")});
	frames.Read(core::Name("another"));
	CHECK(frames.Nodes().empty());
}

TEST_CASE("pipeline panels close in any order and read one viewport each", "[studio][hooks]") {
	render::Renderer renderer;
	studio::RenderPipelineRecording recording(renderer);
	studio::RenderPipelineFrames first(renderer, recording), second(renderer, recording);
	const auto on = [&] { return RenderHooks(renderer).Has(core::HookFamily::Render); };
	const auto close = [](studio::RenderPipelineFrames &frames) {
		frames.EndPanels();
		frames.EndPanels();
	};
	first.Read(core::Name("shown"));
	second.Read(core::Name("shown"), studio::RenderPipelineFrames::PanelView{.Slot = 1, .Panels = 2});
	close(first);
	CHECK(on());

	// Two viewports draw one pipeline. A slot past them is a mirror's or a portal's.
	const auto at = [](size_t slot, double milliseconds) {
		RenderNodeRecord record = Record(RenderBoundary::Node, "shadow-node", 7, milliseconds, "shown");
		record.Source.ViewSlot = slot;
		return record;
	};
	second.Add(std::array{at(0, 1), at(1, 2), at(5, 4)});
	REQUIRE(second.Nodes().size() == 2);
	CHECK(second.Nodes()[0].CpuMilliseconds == 2);
	second.Read(core::Name("shown"), studio::RenderPipelineFrames::PanelView{.Slot = 0, .Panels = 2});
	CHECK(second.Nodes().empty());

	first.Read(core::Name("shown"));
	close(second);
	CHECK(on());
	close(first);
	CHECK_FALSE(on());
}

TEST_CASE("pipeline panels show what each depth of captures costs", "[studio][hooks][recursion]") {
	render::Renderer renderer;
	studio::RenderPipelineFrames frames(renderer);
	frames.Read(core::Name("shown"));
	const core::Name node("surface-capture");

	// Two views of one frame, over an older one, beside another pipeline's.
	frames.Add(
		std::array{
			Captures(1, "shown", {{9, 9000}, {9, 9000}}),
			Captures(2, "shown", {{2, 800}, {3, 300}, {1, 25}}),
			Captures(2, "hidden", {{7, 7000}}),
			Captures(2, "shown", {{1, 400}, {1, 100}}),
		}
	);
	frames.Add(
		std::array{
			Record(RenderBoundary::PassGpu, "surface-capture", 2, 1.0, "shown"),
			Record(RenderBoundary::PassGpu, "surface-capture.depth-2", 2, .5, "shown"),
			Record(RenderBoundary::PassGpu, "surface-capture.depth-2", 2, .25, "shown"),
			Record(RenderBoundary::PassGpu, "surface-capture.depth-3", 2, .125, "shown"),
		}
	);
	auto depths = frames.Captures(node);
	CHECK(depths[0].Views == 3);
	CHECK(depths[0].Pixels == 1200);
	CHECK(depths[1].Views == 4);
	CHECK(depths[1].Pixels == 400);
	CHECK(depths[2].Views == 1);
	CHECK(depths[3].Views == 0);
	CHECK(depths[0].Gpu == 1.0);
	CHECK(depths[1].Gpu == .75);
	CHECK(depths[2].Gpu == .125);

	// The deeper levels are part of the node's own time.
	graph::ProfilePass pass;
	pass.Name = node;
	pass.Kind = node;
	frames.Time(pass);
	CHECK(pass.Elapsed == 1875);

	// The next frame starts again, and another pipeline forgets it.
	frames.Add(std::array{Captures(3, "shown", {{1, 64}})});
	frames.Add(std::array{Record(RenderBoundary::PassGpu, "surface-capture", 3, .5, "shown")});
	depths = frames.Captures(node);
	CHECK(depths[0].Views == 1);
	CHECK(depths[0].Gpu == .5);
	CHECK(depths[1].Views == 0);
	CHECK(depths[1].Gpu == 0);
	frames.Read(core::Name("another"));
	CHECK(frames.Captures(node)[0].Views == 0);
}

TEST_CASE("a world may pick the project's frames and the engine's", "[studio][pipeline]") {
	engine::graph::PipelineSet profiles;
	const engine::core::Name own("A Frame Of My Own"), replaced("PathTraced");
	REQUIRE(profiles.Set(own, engine::graph::DefaultPbrDocument()));
	REQUIRE(profiles.Set(replaced, engine::graph::DefaultPbrDocument()));
	const std::vector<engine::core::Name> names = studio::render_pipeline::FrameChoices(profiles);
	CHECK(names.front() == own);
	for (const engine::core::Name builtin : engine::graph::BuiltinFrames())
		CHECK(std::ranges::count(names, builtin) == 1);
	CHECK(names.size() == engine::graph::BuiltinFrames().size() + 1);

	// For a player without rays only the frames that trace none are offered, whatever their names.
	const engine::core::Name rays("Raster By Name Only");
	REQUIRE(profiles.Set(rays, *engine::graph::BuiltinFrame(engine::core::Name("RayTracedQuality"))));
	const std::vector<engine::core::Name> quiet = studio::render_pipeline::FallbackChoices(profiles);
	for (const char *fits : {"A Frame Of My Own", "PathTraced", "DefaultPBR", "RasterUpscaled", "Default2D"})
		CHECK(std::ranges::count(quiet, engine::core::Name(fits)) == 1);
	for (const char *traces : {"Raster By Name Only", "RayTracedPerformance", "RayTracedQuality"})
		CHECK(std::ranges::count(quiet, engine::core::Name(traces)) == 0);
}
