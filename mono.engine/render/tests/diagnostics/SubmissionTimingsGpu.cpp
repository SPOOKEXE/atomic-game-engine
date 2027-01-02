#include "../RenderFixture.hpp"
#include "diagnostics/SubmissionTimings.hpp"

#include <engine/core/GpuFrameGraph.hpp>
#include <engine/testing/Suite.hpp>

#include <SDL3/SDL_gpu.h>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string_view>

TEST_SUITE_ID("engine.render.submissiontimingsgpu")

TEST_CASE("Work submitted beside a frame reports its device time by name", "[render][gpu][timestamps]") {
	using namespace engine;
	using core::GpuFrameGraph;

	render::test::FixtureDevice fixture;
	fixture.Initialise();
	if (fixture.Render.BackendName() != "vulkan") SKIP("Vulkan timestamps require the Vulkan backend.");
	auto *device = static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device);

	struct OpenGraph {
		SDL_GPUDevice *Device;
		explicit OpenGraph(SDL_GPUDevice *device) : Device(device) {
			GpuFrameGraph::SetEnabled(true);
		}
		~OpenGraph() {
			(void)SDL_WaitForGPUIdle(Device);
			render::ReleaseSubmissionRanges(Device);
			GpuFrameGraph::SetEnabled(false);
		}
	};

	const auto submit = [&](std::string_view name, bool ended = true) {
		SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(device);
		REQUIRE(command != nullptr);
		render::SubmissionRange timing(device, command, name);
		if (ended) timing.End();
		REQUIRE(SDL_SubmitGPUCommandBuffer(command));
	};
	const auto drain = [&] {
		REQUIRE(SDL_WaitForGPUIdle(device));
		render::CollectSubmissionRanges(device);
		core::GpuFrameSample sample;
		GpuFrameGraph::Drain(sample);
		return sample;
	};
	const auto named = [](const core::GpuFrameSample &sample, std::string_view name) {
		return std::ranges::count_if(sample.Spans, [&](const core::FrameSpan &span) {
			return span.Name == name && span.Milliseconds >= 0.0f;
		});
	};

	// A graph nobody looks at costs no timestamp.
	GpuFrameGraph::SetEnabled(false);
	submit("gpu unseen");
	{
		const OpenGraph open(device);
		CHECK(named(drain(), "gpu unseen") == 0);

		// Several in flight keep their own names, and one that was never ended reports nothing.
		submit("gpu first");
		submit("gpu second");
		submit("gpu second");
		submit("gpu left out", false);
		const core::GpuFrameSample several = drain();
		CHECK(named(several, "gpu first") == 1);
		CHECK(named(several, "gpu second") == 2);
		CHECK(named(several, "gpu left out") == 0);
		CHECK(several.Dropped == 0);
		CHECK(drain().Spans.empty());

		// More than there is room for are counted, and the room comes back.
		for (uint32_t index = 0; index < render::SubmissionTimestamps::SLOTS + 3; ++index)
			submit("gpu many");
		const core::GpuFrameSample many = drain();
		CHECK(named(many, "gpu many") == render::SubmissionTimestamps::SLOTS);
		CHECK(many.Dropped == 3);
		submit("gpu after");
		CHECK(named(drain(), "gpu after") == 1);

		// Work that did not come about.
		render::SubmissionRange nothing(device, nullptr, "gpu nothing");
		nothing.End();
		CHECK(drain().Spans.empty());
	}
}
