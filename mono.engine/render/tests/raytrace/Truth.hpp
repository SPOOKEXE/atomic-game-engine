#pragma once

// The picture a frame should have come to: every light followed by rays.

#include "../StageFixture.hpp"
#include "raytrace/PathTracer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <utility>

namespace engine::render::test {
	// The stage's view as the `reference-trace` node settles on it. The view keeps its
	// own frame and history.
	//
	// @param samples Paths a pixel.
	// @param rests   How many frames it has to stay settled, for a scene that gets finer by
	//                itself a while after it has arrived.
	// @param most    Frames without another tile until it counts as stuck.
	inline HdrImage TracedTruth(
		Stage &stage, uint32_t samples, uint32_t bounces, uint32_t aFrame = 64, int rests = 1, int most = 1000
	) {
		const core::Name pipeline = stage.View.Pipeline;
		const size_t slot = stage.View.Slot;
		stage.View.Pipeline = core::Name("truth");
		stage.View.Slot = 20;
		stage.Use(
			BeforeOutput(
				graph::Write(graph::DefaultPbrDocument()),
				"resource \"radiance\" storage RGBA16F\nnode \"reference\" \"reference-trace\" view\n"
				"reads \"view-camera\" \"camera\"\nwrites \"radiance\" \"radiance\"\n"
				"set \"noise-target\" \"0\"\nset \"samples-per-frame\" \"" +
					std::to_string(aFrame) + "\"\nset \"sample-target\" \"" + std::to_string(samples) +
					"\"\nset \"max-bounces\" \"" + std::to_string(bounces) + "\"\n"
			) +
			ExportNode("image-export", "radiance")
		);
		const auto state = [&stage] {
			return ReferenceStateOf(stage.Fixture.Render, stage.View.Slot, core::Name("reference"));
		};
		const auto settled = [&state] { return state().Phase == ReferencePhase::Converged; };
		// The scene arrives over the first few frames, and only then does it count. The
		// first draw is also what tells it that the last picture is over.
		stage.Draw();
		std::pair<uint32_t, uint32_t> last;
		for (int frame = 0, stuck = 0, still = 0; stuck < most && still < rests; ++frame, ++stuck) {
			// One that keeps starting again gets nowhere either.
			REQUIRE(frame < most * 100);
			stage.Draw();
			// Too heavy for the device's other users; the log says why.
			REQUIRE(state().Phase != ReferencePhase::Stopped);
			still = settled() ? still + 1 : 0;
			// A heavy scene takes many frames to a sample.
			const std::pair now(state().Samples, state().Tiles);
			if (now > last) stuck = 0;
			last = now;
		}
		REQUIRE(settled());
		HdrImage image = stage.Capture("image-export");
		stage.View.Pipeline = pipeline;
		stage.View.Slot = slot;
		return image;
	}
}
