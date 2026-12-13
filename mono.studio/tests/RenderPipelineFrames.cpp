#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <studio/RenderPipelineFrames.hpp>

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
