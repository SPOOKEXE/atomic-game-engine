// The `render` family on a real device: what a frame reports, that device time
// arrives for frames that were recorded, and that nothing is recorded when off.

#include "../RenderFixture.hpp"

#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <map>
#include <tuple>

TEST_SUITE_ID("engine.render.pipelinerecords-gpu")
TEST_DEPENDS("engine.render.pipelinerecords")
TEST_DEPENDS("engine.render.pipelinereaders")

TEST_CASE("a drawn frame reports its nodes, passes, stages and device times", "[render][gpu]") {
	using namespace engine;
	using namespace engine::render;
	test::FixtureDevice fixture;
	fixture.Initialise();
	auto &renderer = fixture.Render;
	renderer.SetProfiling(ProfilingTier::Full);
	SceneTarget target{16, 16};
	View view;
	view.World = 3;
	view.WorldName = core::Name("observed-world");
	view.Slot = 1;
	view.Target = &target;
	OverlayImage overlay;
	const auto frame = [&] { return renderer.Render(std::span(&view, 1), overlay, nullptr, false); };

	frame();
	CHECK(RenderNodeRecords(renderer).empty());
	CHECK(RenderStageRecords(renderer).empty());
	const auto identity = renderer.ResolvePipelineIdentity(view.Pipeline);
	REQUIRE(identity.has_value());
	{
		const RenderHookScope on(renderer);
		const FrameResult result = frame();
		REQUIRE(result.Submitted);
		const auto stages = RenderStageRecords(renderer);
		REQUIRE_FALSE(stages.empty());
		const RenderStageRecord &drawn = stages.back();
		REQUIRE(drawn.Boundary == RenderBoundary::Frame);
		CHECK(drawn.Outcome == RenderOutcome::Submitted);
		CHECK(drawn.Source.World == view.World);
		CHECK(drawn.Source.WorldName == view.WorldName);
		CHECK(drawn.Work.DrawCalls == result.DrawCalls);
		CHECK(drawn.Work.Dispatches == result.ComputeDispatches);
		CHECK(drawn.LiveBytes == renderer.MemoryStatistics().LiveBytes);
		CHECK(std::ranges::count(stages, RenderBoundary::View, &RenderStageRecord::Boundary) == 1);
		CHECK(std::ranges::count(stages, RenderBoundary::ScenePlan, &RenderStageRecord::Boundary) == 1);

		size_t ran = 0;
		size_t passes = 0;
		for (const RenderNodeRecord &node : RenderNodeRecords(renderer)) {
			INFO(node.Name.Text());
			CHECK(node.Source.Frame == drawn.Source.Frame);
			CHECK(node.Source.ViewSlot == view.Slot);
			CHECK(node.Source.Pipeline == identity->Name);
			CHECK(node.BeginMilliseconds >= 0.0);
			passes += node.Boundary == RenderBoundary::Pass ? 1 : 0;
			if (node.Boundary != RenderBoundary::Node) continue;
			ran++;
			CHECK(node.Accepted);
			// Each value is a tick count converted to milliseconds separately, so a
			// node ending with the frame can sum one rounding step past it.
			CHECK(node.BeginMilliseconds + node.CpuMilliseconds <= drawn.CpuMilliseconds + 1.0e-9);
		}
		CHECK(ran > 0);
		CHECK(passes > 0);

		if (renderer.Timed()) {
			// Only some frames are timed, and a timing is read by a later frame.
			std::map<std::tuple<uint64_t, size_t, uint32_t>, size_t> recorded, timed;
			uint64_t last = LatestRenderRecord(renderer);
			for (int index = 0; index < 16; index++) {
				REQUIRE(SDL_WaitForGPUIdle(static_cast<SDL_GPUDevice *>(renderer.Backend().Device)));
				frame();
				for (const RenderNodeRecord &node : RenderNodeRecords(renderer, last)) {
					last = node.Source.Sequence;
					const std::tuple pass{node.Source.Frame, node.Source.ViewSlot, node.Name.Id()};
					if (node.Boundary == RenderBoundary::Pass) recorded[pass]++;
					if (node.Boundary != RenderBoundary::PassGpu) continue;
					CHECK(node.Available.Has(RenderField::GpuTime));
					CHECK(node.GpuMilliseconds >= 0.0);
					timed[pass]++;
				}
			}
			CHECK_FALSE(timed.empty());
			// Every range a timed frame recorded comes back once.
			for (const auto &[pass, times] : timed)
				if (const auto found = recorded.find(pass); found != recorded.end())
					CHECK(times == found->second);
		}
	}
	frame();
	CHECK(RenderNodeRecords(renderer).empty());
	CHECK(RenderStageRecords(renderer).empty());
}
