#pragma once

// The picture a frame should have come to: every light followed by rays.

#include "../StageFixture.hpp"
#include "raytrace/PathTracer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

namespace engine::render::test {
	// The stage's view as the `reference-trace` node settles on it. The view keeps its
	// own frame and history.
	//
	// @param samples Paths a pixel.
	inline HdrImage TracedTruth(Stage &stage, uint32_t samples, uint32_t bounces, uint32_t aFrame = 64) {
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
		const auto settled = [&stage] {
			return ReferenceStateOf(stage.Fixture.Render, stage.View.Slot, core::Name("reference")).Phase ==
				   ReferencePhase::Converged;
		};
		// The scene arrives over the first few frames, and only then does it count. The
		// first draw is also what tells it that the last picture is over.
		for (int frame = 0; frame < 400 && (frame < 2 || !settled()); ++frame)
			stage.Draw();
		REQUIRE(settled());
		HdrImage image = stage.Capture("image-export");
		stage.View.Pipeline = pipeline;
		stage.View.Slot = slot;
		return image;
	}
}
