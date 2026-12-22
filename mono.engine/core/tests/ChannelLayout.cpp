#include <engine/core/ChannelLayout.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.core.channellayout")

using engine::core::ChannelLayout;

namespace {
	constexpr int8_t ZERO = ChannelLayout::ZERO, ONE = ChannelLayout::ONE;
}

TEST_CASE("a channel layout numbers the distinct channels in order", "[core][channellayout]") {
	CHECK(ChannelLayout{}.Components() == 4);
	CHECK(ChannelLayout::Grey().Components() == 1);
	CHECK(ChannelLayout{{ZERO, ONE, ZERO, ONE}}.Components() == 0);

	// White with its shape in alpha, and a tangent plane's two values swapped.
	const auto decal = ChannelLayout::FromTags(std::array{int(ONE), int(ONE), int(ONE), 9});
	CHECK(decal == ChannelLayout{{ONE, ONE, ONE, 0}});
	CHECK(decal.Source(0) == 3);
	const auto swapped = ChannelLayout::FromTags(std::array{40, 7, 40, 7});
	CHECK(swapped == ChannelLayout{{0, 1, 0, 1}});
	CHECK(swapped.Source(1) == 1);
}

TEST_CASE("a channel layout holds only images that lose nothing in it", "[core][channellayout]") {
	const ChannelLayout plain, grey = ChannelLayout::Grey();
	const ChannelLayout greyAlpha{{0, 0, 0, 1}}, black{{ZERO, ZERO, ZERO, ONE}}, red = ChannelLayout::Red();
	for (const auto &layout : {plain, grey, greyAlpha, black, red}) {
		CHECK(plain.Holds(layout));
		CHECK(layout.Holds(layout));
	}
	CHECK(grey.Holds(black));
	CHECK(greyAlpha.Holds(grey));
	CHECK_FALSE(grey.Holds(greyAlpha));
	CHECK_FALSE(grey.Holds(red));
	CHECK_FALSE(black.Holds(grey));
	CHECK_FALSE(red.Holds(plain));
}
