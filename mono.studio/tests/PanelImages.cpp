#include "PanelImages.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("studio.panel-images")

TEST_CASE("a dragged viewport is remade by the step, and exactly once let go", "[studio][viewport]") {
	studio::PanelImages images;
	const auto width = [&](uint32_t panel, bool dragged) {
		const studio::ViewportTargetSize size = images.SizeFor(1, {panel, 600}, dragged);
		CHECK(size.Height == 600);
		return size.Width;
	};
	CHECK(width(1000, false) == 1000);
	uint32_t sizes = 0, last = 1000;
	for (uint32_t panel = 999; panel >= 800; --panel) {
		const uint32_t drawn = width(panel, true);
		REQUIRE(drawn - panel < studio::VIEWPORT_DRAG_STEP_PIXELS);
		sizes += drawn != last;
		last = drawn;
	}
	CHECK(sizes == 200 / studio::VIEWPORT_DRAG_STEP_PIXELS);
	CHECK(width(800, false) == 800);
	// Another panel has a size of its own.
	CHECK(images.SizeFor(0, {640, 480}, true).Width == 640);
}

TEST_CASE("a viewport out of sight gives its images back once", "[studio][viewport]") {
	studio::PanelImages images;
	// One that never was in sight has none.
	CHECK_FALSE(images.IsIdle(0, false, 100.0));
	CHECK_FALSE(images.IsIdle(0, true, 100.0));
	CHECK_FALSE(images.IsIdle(0, false, 104.0));
	CHECK(images.IsIdle(0, false, 105.0));
	// They could not be released yet.
	CHECK(images.IsIdle(0, false, 105.1));
	images.Gave(0);
	CHECK_FALSE(images.IsIdle(0, false, 200.0));
	CHECK_FALSE(images.IsIdle(0, true, 201.0));
	CHECK(images.IsIdle(0, false, 206.0));
}
