#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <resources/ResourcePreview.hpp>

TEST_SUITE_ID("engine.render.resourcepreview")

using engine::render::ImageMode;
using engine::render::ResourcePreviewRoute;
using engine::render::ResourcePreviewSlots;

TEST_CASE("a preview route includes its pipeline resource and viewport", "[render][preview]") {
	const ResourcePreviewRoute wanted{
		engine::core::Name("Default PBR#7"), engine::core::Name("tonemapped"), 2
	};
	CHECK(
		wanted ==
		ResourcePreviewRoute{engine::core::Name("Default PBR#7"), engine::core::Name("tonemapped"), 2}
	);
	CHECK_FALSE(
		wanted == ResourcePreviewRoute{engine::core::Name("Thermal#7"), engine::core::Name("tonemapped"), 2}
	);
	CHECK_FALSE(
		wanted == ResourcePreviewRoute{engine::core::Name("Default PBR#7"), engine::core::Name("depth"), 2}
	);
	CHECK_FALSE(
		wanted ==
		ResourcePreviewRoute{engine::core::Name("Default PBR#7"), engine::core::Name("tonemapped"), 1}
	);
}

TEST_CASE("a retained preview is never rewritten while the interface reads it", "[render][preview]") {
	ResourcePreviewSlots slots;
	CHECK_FALSE(slots.Ready);
	CHECK(slots.Writable() == 0);

	slots.Publish(slots.Writable());
	REQUIRE(slots.Ready);
	CHECK(slots.Visible == 0);
	CHECK(slots.Writable() == 1);

	slots.Publish(slots.Writable());
	CHECK(slots.Visible == 1);
	CHECK(slots.Writable() == 0);
}

TEST_CASE(
	"a resized preview keeps showing the last image until the new one is published", "[render][preview]"
) {
	ResourcePreviewSlots slots;
	slots.Made(slots.Writable(), 256, 128);
	slots.Publish(slots.Writable());
	REQUIRE(slots.VisibleAspect() == 2.0f);

	// The source shrinks. Only the writable slot is remade; the interface still
	// reads the old image at its old shape.
	const uint8_t writable = slots.Writable();
	CHECK_FALSE(slots.Fits(writable, 64, 128));
	CHECK(slots.Fits(slots.Visible, 256, 128));
	slots.Made(writable, 64, 128);
	CHECK(slots.Ready);
	CHECK(slots.VisibleAspect() == 2.0f);

	slots.Publish(writable);
	CHECK(slots.VisibleAspect() == 0.5f);
	CHECK_FALSE(slots.Fits(slots.Writable(), 64, 128));
}

TEST_CASE("image preview uniforms distinguish channels from spectrum reversal", "[render][preview]") {
	const auto ordinary = ImageMode(false, false);
	CHECK(ordinary.SingleChannel == 0.0f);
	CHECK(ordinary.ReverseSpectrum == 0.0f);
	CHECK(ordinary.DepthShare == 0.0f);

	const auto reversedDepth = ImageMode(true, true, 0.001f);
	CHECK(reversedDepth.SingleChannel == 1.0f);
	CHECK(reversedDepth.ReverseSpectrum == 1.0f);
	CHECK(reversedDepth.DepthShare == 0.001f);
}
