#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <glm/ext/matrix_clip_space.hpp>

#include <array>
#include <client/CameraTemporalSamples.hpp>

TEST_SUITE_ID("client.camera-temporal-samples")
TEST_DEPENDS("engine.render.upscale")

using namespace engine;

TEST_CASE("only what a picture cannot follow is stamped a cut", "[client][presentation]") {
	client::CameraTemporalSamples samples;
	uint64_t epoch = 1;
	render::SceneTarget target{640, 360};
	render::View view;
	view.WorldName = core::Name("Alpha");
	view.CameraTemporalId = "native/Alpha/7";
	view.Target = &target;
	// The product builds its view anew each frame, so no stamp lives on in it.
	const auto stamp = [&] {
		view.CameraCut = false;
		samples.Stamp(std::span(&view, 1), [&](core::Name) { return epoch; });
		return view.CameraCut;
	};
	CHECK(stamp());
	CHECK(view.CameraTemporalSequence == 1);
	CHECK_FALSE(stamp());

	// Lenses that move, each its own way, go on counting.
	for (int frame = 0; frame < 20; ++frame) {
		INFO("frame " << frame);
		view.Camera.FieldOfViewRadians *= 0.97f;
		view.Camera.OrthographicSize *= 1.02f;
		view.Camera.ObliqueAngleRadians += 0.01f;
		view.Camera.FarPlane += 1.0f;
		CHECK_FALSE(stamp());
	}
	CHECK(view.CameraTemporalSequence == 22);
	view.Projection = glm::perspective(1.0f, 1.6f, 0.1f, 100.0f);
	CHECK(stamp());
	(*view.Projection)[0][0] *= 1.01f;
	CHECK_FALSE(stamp());
	view.Projection.reset();
	CHECK(stamp());
	CHECK_FALSE(stamp());

	view.Camera.Projection = scene::CameraProjection::Orthographic;
	CHECK(stamp());
	target.Width = 800;
	CHECK(stamp());
	++epoch;
	CHECK(stamp());
	CHECK(view.CameraTemporalSequence == 1);
	view.CameraTemporalId = "native/Alpha/8";
	CHECK(stamp());
	CHECK_FALSE(stamp());

	// With no active camera a picture still goes on, and no capture trusts its motion.
	view.CameraTemporalId.clear();
	CHECK(stamp());
	CHECK_FALSE(stamp());
	CHECK(view.CameraTemporalSequence == 0);

	// Two slots that show one camera do not skip each other's frames.
	view.CameraTemporalId = "native/Alpha/9";
	std::array views{view, view};
	views[1].Slot = view.Slot + 1;
	for (uint64_t frame = 1; frame < 4; ++frame) {
		samples.Stamp(views, [&](core::Name) { return epoch; });
		CHECK(views[0].CameraTemporalSequence == frame);
		CHECK(views[1].CameraTemporalSequence == frame);
	}
	samples.Forget("native/Alpha/");
	CHECK(stamp());
}
