#include <engine/core/types/Color3.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.core.types.color3")

using Catch::Approx;
using engine::core::Color3;

TEST_CASE("FromRGB applies the piecewise sRGB curve per channel and FromLinear does not", "[color3]") {
	// Mid grey is around 0.216 linear, not 0.5. Getting this wrong is why
	// lighting looks washed out, and it looks plausible enough to ship.
	const Color3 mixed = Color3::FromRGB(0, 128, 255);
	REQUIRE(mixed.R == Approx(0.0f));
	REQUIRE(mixed.G == Approx(0.2158f).margin(0.001f));
	REQUIRE(mixed.B == Approx(1.0f));

	// Below the knee sRGB is linear, at channel/12.92, where a pure 2.2 power
	// is visibly wrong and ambient terms live. Above it, the exponential branch.
	REQUIRE(Color3::FromRGB(10, 10, 10).R == Approx((10.0f / 255.0f) / 12.92f).margin(1e-5));
	REQUIRE(Color3::FromRGB(200, 200, 200).R == Approx(0.5776f).margin(0.001f));

	// The escape hatch for a value already in linear space. Running it through
	// the transfer function twice is the other half of the washed-out bug.
	const Color3 raw = Color3::FromLinear(0.5f, 0.25f, 0.125f);
	REQUIRE(raw.R == Approx(0.5f));
	REQUIRE(raw.G == Approx(0.25f));
	REQUIRE(raw.B == Approx(0.125f));
}

TEST_CASE("arithmetic is component-wise and lerp hits both ends", "[color3]") {
	const Color3 a = Color3::FromLinear(0.2f, 0.4f, 0.6f);
	const Color3 b = Color3::FromLinear(0.1f, 0.1f, 0.1f);

	REQUIRE((a + b).R == Approx(0.3f));
	REQUIRE((a * 2.0f).G == Approx(0.8f));
	// Component-wise, which is what tinting is.
	REQUIRE((a * b).B == Approx(0.06f));

	const Color3 black = Color3::FromLinear(0.0f, 0.0f, 0.0f);
	const Color3 white = Color3::FromLinear(1.0f, 1.0f, 1.0f);
	REQUIRE(black.Lerp(white, 0.0f) == black);
	REQUIRE(black.Lerp(white, 1.0f) == white);
	REQUIRE(black.Lerp(white, 0.5f).R == Approx(0.5f));
}

TEST_CASE("HSV and hex round-trip the stored channels", "[color3]") {
	// The six hue sectors land on the primaries and secondaries.
	CHECK(Color3::FromHSV(0.0f, 1.0f, 1.0f) == Color3(1.0f, 0.0f, 0.0f));
	CHECK(Color3::FromHSV(1.0f / 3.0f, 1.0f, 1.0f).G == Approx(1.0f));
	CHECK(Color3::FromHSV(1.0f / 3.0f, 1.0f, 1.0f).R == Approx(0.0f).margin(1e-6));
	CHECK(Color3::FromHSV(5.0f / 6.0f, 1.0f, 1.0f).B == Approx(1.0f));
	CHECK(Color3::FromHSV(1.0f, 1.0f, 1.0f) == Color3::FromHSV(0.0f, 1.0f, 1.0f));
	CHECK(Color3::FromHSV(0.3f, 0.0f, 0.5f) == Color3(0.5f, 0.5f, 0.5f));

	float hue = -1.0f, saturation = -1.0f, value = -1.0f;
	Color3::FromHSV(0.7f, 0.4f, 0.9f).ToHSV(hue, saturation, value);
	CHECK(hue == Approx(0.7f));
	CHECK(saturation == Approx(0.4f));
	CHECK(value == Approx(0.9f));
	Color3(0.5f, 0.5f, 0.5f).ToHSV(hue, saturation, value);
	CHECK(hue == 0.0f);
	CHECK(saturation == 0.0f);

	CHECK(Color3(1.0f, 0.5f, 0.0f).ToHex() == "ff8000");
	CHECK(Color3(2.0f, -1.0f, 0.0f).ToHex() == "ff0000");
	Color3 read;
	REQUIRE(Color3::FromHex("#FF8000", read));
	CHECK(read.ToHex() == "ff8000");
	REQUIRE(Color3::FromHex("0f0", read));
	CHECK(read == Color3(0.0f, 1.0f, 0.0f));
	CHECK_FALSE(Color3::FromHex("#12345", read));
	CHECK_FALSE(Color3::FromHex("zzzzzz", read));
	CHECK(read == Color3(0.0f, 1.0f, 0.0f));
}
