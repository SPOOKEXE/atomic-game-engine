#pragma once

// The picture `reference-trace` settles on, which the real-time rays are held against.

#include "../StageFixture.hpp"
#include "raytrace/PathTracer.hpp"

#include <string>

namespace engine::render::test {
	// The settled picture of the scene as it stands, over the bounces that still show.
	//
	// @param rests How many frames it has to stay settled, for a scene that gets finer by
	//              itself a while after it has arrived.
	// @param most Frames until it counts as stuck.
	inline HdrImage Settled(Stage &stage, int rests = 1, int most = 1000) {
		const core::Name pipeline = stage.View.Pipeline, node("reference");
		const size_t slot = stage.View.Slot;
		stage.View.Pipeline = core::Name("truth");
		stage.View.Slot = 20;
		stage.Use(
			BeforeOutput(
				graph::Write(graph::DefaultPbrDocument()),
				"resource \"radiance\" storage RGBA16F\nnode \"reference\" \"reference-trace\" view\n"
				"reads \"view-camera\" \"camera\"\nwrites \"radiance\" \"radiance\"\n"
				"set \"samples-per-frame\" \"64\"\nset \"noise-target\" \"0\"\n"
				"set \"sample-target\" \"2048\"\nset \"max-bounces\" \"6\"\n"
			) +
			ExportNode("image-export", "radiance")
		);
		// The trees arrive over the first few frames, and only then does it count.
		const auto settled = [&] {
			return ReferenceStateOf(stage.Fixture.Render, stage.View.Slot, node).Phase ==
				   ReferencePhase::Converged;
		};
		// The first draw is also what tells it that the last picture is over.
		stage.Draw();
		for (int frame = 0, still = 0; frame < most && still < rests; ++frame) {
			stage.Draw();
			still = settled() ? still + 1 : 0;
		}
		REQUIRE(settled());
		HdrImage image = stage.Capture("image-export");
		stage.View.Pipeline = pipeline;
		stage.View.Slot = slot;
		return image;
	}
}
