#include "capture/SurfaceOcclusion.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.render.surfaceocclusion")

using engine::core::CFrame;
using engine::core::Vector3;
using engine::render::SkipOccludedCapture;
using engine::render::SurfaceSighting;

TEST_CASE(
	"a mirror that covered no pixels skips its capture until it is seen", "[render][surface-occlusion]"
) {
	const CFrame eye(Vector3{0, 2, 10});
	const Vector3 centre{0, 2, 0};
	const Vector3 normal{0, 0, 1};
	SurfaceSighting seen{100, 0, eye, centre, normal};

	// Hidden, recently measured, nothing moved: skipped.
	CHECK(SkipOccludedCapture(seen, 102, 0.1, eye, centre, normal));

	// Seen in the latest measurement: captured.
	seen.Pixels = 1;
	CHECK_FALSE(SkipOccludedCapture(seen, 102, 0.1, eye, centre, normal));
	seen.Pixels = 0;

	// Never measured, or measured too long ago: captured.
	CHECK_FALSE(SkipOccludedCapture(SurfaceSighting{}, 102, 0.1, eye, centre, normal));
	CHECK_FALSE(SkipOccludedCapture(
		seen, 100 + engine::render::OCCLUSION_MAX_AGE_FRAMES + 1, 0.1, eye, centre, normal
	));

	// The periodic refresh still captures a hidden mirror now and then.
	CHECK_FALSE(
		SkipOccludedCapture(seen, 102, engine::render::OCCLUSION_REFRESH_SECONDS, eye, centre, normal)
	);

	// A camera cut, a turn or a moving pane wakes it at once.
	CHECK_FALSE(SkipOccludedCapture(seen, 102, 0.1, CFrame(Vector3{0, 2, 30}), centre, normal));
	CHECK_FALSE(SkipOccludedCapture(
		seen, 102, 0.1, CFrame::LookAt(eye.Position, eye.Position + Vector3{1, 0, -1}), centre, normal
	));
	CHECK_FALSE(SkipOccludedCapture(seen, 102, 0.1, eye, centre + Vector3{1, 0, 0}, normal));
	CHECK_FALSE(SkipOccludedCapture(seen, 102, 0.1, eye, centre, Vector3{0, 0.2f, 1}.Unit()));
}
