#include "RendererAccess.hpp"
#include "RendererState.hpp"

#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>

TEST_SUITE_ID("engine.render.pipelinereaders")
TEST_DEPENDS("engine.render.pipelinerecords")
TEST_TIER("fast")

using namespace engine;
using namespace engine::render;

TEST_CASE("readers add up records and put the family back", "[render][hooks]") {
	Renderer renderer;
	auto &recorder = RendererAccess::State(renderer)->Recorder;
	CHECK_FALSE(RenderHooks(renderer).Has(core::HookFamily::Render));
	const core::Name pass("lit");
	{
		RenderCounterReader work(renderer);
		RenderPassTimes times(renderer);
		const FrameResult result;
		View view;
		view.World = 1;
		const auto draw = [&](uint64_t generations) {
			recorder.BeginFrame(nullptr, std::span(&view, 1));
			{
				const CountScope counts(recorder.Counts());
				recorder.BeginView(view, {}, result);
				recorder.BeginPass(pass);
				Count(RenderCounter::WeatherFieldDispatches, 2);
				recorder.EndPass();
				recorder.EndView();
			}
			const auto source = recorder.Source();
			const std::array levels{
				PipelineRecorder::WorldLevels{.World = 1, .WeatherGenerations = generations}
			};
			recorder.EndFrame({.Outcome = RenderOutcome::Submitted, .Worlds = levels});
			return *source;
		};

		const auto first = draw(4);
		const auto second = draw(3);
		CHECK(work[RenderCounter::WeatherFieldDispatches] == 4);
		// A level is what the last frame left, not a sum.
		CHECK(work[RenderCounter::WeatherGenerations] == 3);
		CHECK(work.Frames() == 2);
		CHECK(work.MissedFrames() == 0);
		draw(0);
		CHECK(work[RenderCounter::WeatherGenerations] == 0);
		CHECK(work.Frames() == 3);
		// More frames than the ring holds, before anybody reads them.
		for (size_t frame = 0; frame < PipelineRecorder::STAGE_CAPACITY; frame++)
			draw(0);
		CHECK(work.Frames() + work.MissedFrames() == 3 + PipelineRecorder::STAGE_CAPACITY);
		CHECK(work.MissedFrames() > 0);
		work.Reset();
		CHECK(work[RenderCounter::WeatherFieldDispatches] == 0);

		// Recording alone is not a timed frame.
		CHECK_FALSE(times.Update());
		CHECK(times.Cpu().contains(pass.Id()));
		CHECK(times.Gpu(pass) == 0.0);
		// Two ranges of one pass add up; a late older frame changes nothing.
		recorder.AddGpuPass(second, pass, 0.5);
		recorder.AddGpuPass(second, pass, 0.25);
		recorder.AddGpuPass(first, pass, 9.0);
		CHECK(times.Update());
		CHECK(times.Gpu(pass) == 0.75);
		CHECK_FALSE(times.Update());
		{
			const RenderHookScope nested(renderer);
			CHECK(RenderHooks(renderer).Has(core::HookFamily::Render));
		}
		CHECK(RenderHooks(renderer).Has(core::HookFamily::Render));
	}
	CHECK_FALSE(RenderHooks(renderer).Has(core::HookFamily::Render));
	CHECK(RenderStageRecords(renderer).empty());
}
