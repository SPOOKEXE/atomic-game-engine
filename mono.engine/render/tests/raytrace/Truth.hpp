#pragma once

// The picture a frame should have come to: every light followed by rays.

#include "../StageFixture.hpp"
#include "raytrace/PathTracer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <vector>

namespace engine::render::test {
	// What the stage's view should have come to. It draws no frames: it waits for the whole
	// world and then for one piece of the picture after another, so a heavy scene costs its
	// rays alone. The view keeps its own frame and history.
	//
	// @param samples Paths a pixel.
	inline HdrImage TracedTruth(Stage &stage, uint32_t samples, uint32_t bounces) {
		View view = stage.View;
		view.Instances = stage.Rows;
		view.Lights = stage.Lights;
		view.Slot = 20;
		HdrImage image{view.Target->Width, view.Target->Height, {}};
		std::vector<float> light;
		ReferenceSettings settings;
		settings.Bounces = bounces;
		REQUIRE(TraceReference(stage.Fixture.Render, view, samples, light, settings));
		image.Pixels.resize(light.size() / 4);
		std::memcpy(image.Pixels.data(), light.data(), light.size() * sizeof(float));
		return image;
	}
}
