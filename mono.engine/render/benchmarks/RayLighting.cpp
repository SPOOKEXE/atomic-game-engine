// The frames that light with rays (R08), whole and by part, on a headless device.
// Run with `just ray-lighting-bench`.

#include "../tests/raytrace/WideLand.hpp"
#include "FrameDevice.hpp"

#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/testing/Bench.hpp>

#include <string>
#include <utility>

TEST_SUITE_ID("engine.render.bench.raylighting")
TEST_DEPENDS("engine.render.raytrace")

namespace {
	using namespace engine;

	// The eye flies over sixteen kilometres with 131,072 things on them.
	void OverLand(render::bench::Device &device) {
		static bool over = false;
		if (over) return;
		over = true;
		device.Rows = std::move(render::test::WideLand(device.Render).Rows);
		device.Seen.InstanceRevision = 7;
		device.Seen.Camera.FieldOfViewRadians = 1.1f;
		device.Seen.Camera.FarPlane = 12'000.0f;
		device.Seen.CameraFrame = core::CFrame::Angles(-0.12f, 0.0f, 0.0f);
		device.Seen.CameraFrame.Position = {0.0f, 60.0f, 0.0f};
		device.Seen.Lighting.Direction = {0.5f, -0.55f, -0.65f};
		device.Step = [](render::bench::Device &on) { on.Seen.CameraFrame.Position.Z -= 0.2f; };
	}

	void Frame(const std::string &name, bool wide = false) {
		render::bench::Device &device = render::bench::Gpu();
		if (wide) OverLand(device);
		device.Frames(
			{"ray-trace",
			 "ray-trace.denoise",
			 "ray-trace.resolve",
			 "path-trace",
			 "path-trace.denoise",
			 "path-trace.resolve",
			 "shadow",
			 "shadow.far",
			 "shadow.middle",
			 "gbuffer",
			 "deferred-lighting",
			 "velocity",
			 "upscale"},
			wide ? name + ", wide" : name,
			graph::Write(*graph::BuiltinFrame(core::Name(name))),
			1,
			wide ? 160 : 8,
			wide ? 240 : 480
		);
	}
}

BENCH("Frame · Raster Upscaled at 1280x720", 1) {
	Frame("Raster Upscaled");
}

BENCH("Frame · Ray Traced Performance at 1280x720", 1) {
	Frame("Ray Traced Performance");
}

BENCH("Frame · Ray Traced Quality at 1280x720", 1) {
	Frame("Ray Traced Quality");
}

BENCH("Frame · Path Traced at 1280x720", 1) {
	Frame("Path Traced");
}

// After the small scene, whose rows the land takes the place of.
BENCH("Wide · Raster Upscaled over 131,072 things", 1) {
	Frame("Raster Upscaled", true);
}

BENCH("Wide · Ray Traced Performance over 131,072 things", 1) {
	Frame("Ray Traced Performance", true);
}

BENCH("Wide · Ray Traced Quality over 131,072 things", 1) {
	Frame("Ray Traced Quality", true);
}

BENCH("Wide · Path Traced over 131,072 things", 1) {
	Frame("Path Traced", true);
}
