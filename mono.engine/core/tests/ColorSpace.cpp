#include <engine/core/types/ColorSpace.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>

TEST_SUITE_ID("engine.core.types.colorspace")

using Catch::Approx;
using namespace engine::core;

namespace {
	Color3 Hex(const char *text) {
		Color3 numbers;
		REQUIRE(Color3::FromHex(text, numbers));
		return DecodeSrgb(numbers);
	}

	void Near(const Color3 &got, const Color3 &wanted, float margin) {
		CHECK(got.R == Approx(wanted.R).margin(margin));
		CHECK(got.G == Approx(wanted.G).margin(margin));
		CHECK(got.B == Approx(wanted.B).margin(margin));
	}
}

TEST_CASE("the spaces agree with the numbers their authors published", "[colorspace]") {
	// CSS Color 4, section on resolving colour values: `#7654CD` is
	// `oklab(54.43237% 0.0681665 -0.1656703)`. https://www.w3.org/TR/css-color-4/
	const Oklab violet = ToOklab(Hex("#7654CD"));
	CHECK(violet.L == Approx(0.5443237f).margin(2e-4f));
	CHECK(violet.A == Approx(0.0681665f).margin(2e-4f));
	CHECK(violet.B == Approx(-0.1656703f).margin(2e-4f));

	// The same document: sRGB blue is `oklch(0.452 0.313 264.1)` and yellow
	// `oklch(0.968 0.211 109.8)`.
	const Oklch blue = ToOklch(Hex("#0000ff"));
	CHECK(blue.L == Approx(0.452f).margin(6e-4f));
	CHECK(blue.C == Approx(0.313f).margin(6e-4f));
	CHECK(blue.H == Approx(264.1f).margin(0.06f));
	const Oklch yellow = ToOklch(Hex("#ffff00"));
	CHECK(yellow.L == Approx(0.968f).margin(6e-4f));
	CHECK(yellow.C == Approx(0.211f).margin(6e-4f));
	CHECK(yellow.H == Approx(109.8f).margin(0.06f));

	// Ottosson's own table: the white point is lightness 1 with no colour.
	const Oklab white = ToOklab({1.0f, 1.0f, 1.0f});
	CHECK(white.L == Approx(1.0f).margin(1e-3f));
	CHECK(white.A == Approx(0.0f).margin(1e-3f));
	CHECK(white.B == Approx(0.0f).margin(1e-3f));

	// WCAG 2: 21 for black on white, and #767676 is the lightest grey that still
	// passes 4.5 on white.
	CHECK(ContrastRatio({}, {1.0f, 1.0f, 1.0f}) == Approx(21.0f));
	CHECK(ContrastRatio(Hex("#767676"), Hex("#ffffff")) >= 4.5f);
	CHECK(ContrastRatio(Hex("#777777"), Hex("#ffffff")) < 4.5f);

	// Black bodies at x and y: illuminant A, 2856 K, as CIE 015 gives it, and 6500 K
	// by the other published fit, of Kim and others (US patent 7024034).
	struct Body {
		float Kelvin;
		double X;
		double Y;
	};
	for (const Body &body : {Body{2856.0f, 0.44758, 0.40745}, Body{6500.0f, 0.3135, 0.3237}}) {
		const double x = body.X / body.Y;
		const double z = (1.0 - body.X - body.Y) / body.Y;
		// XYZ to linear sRGB, IEC 61966-2-1.
		const double r = 3.2406 * x - 1.5372 - 0.4986 * z;
		const double g = -0.9689 * x + 1.8758 + 0.0415 * z;
		const double b = 0.0557 * x - 0.2040 + 1.0570 * z;
		const double high = std::max({r, g, b});
		Near(FromTemperature(body.Kelvin), {float(r / high), float(g / high), float(b / high)}, 3e-3f);
	}
	CHECK(FromTemperature(10000.0f).B == 1.0f);
	CHECK(FromTemperature(10000.0f).R < 0.7f);
	CHECK(FromTemperature(1000.0f).B == 0.0f);
	CHECK(FromTemperature(0.0f) == FromTemperature(COOLEST_KELVIN));
	CHECK(FromTemperature(std::nanf("")) == FromTemperature(COOLEST_KELVIN));
	CHECK(FromTemperature(1e9f) == FromTemperature(HOTTEST_KELVIN));
}

TEST_CASE("every space gives a colour back over the whole cube", "[colorspace]") {
	float worst = 0.0f;
	float worstCurve = 0.0f;
	for (int r = 0; r <= 17; r++) {
		for (int g = 0; g <= 17; g++) {
			for (int b = 0; b <= 17; b++) {
				const Color3 numbers{float(r) / 17.0f, float(g) / 17.0f, float(b) / 17.0f};
				const Color3 light = DecodeSrgb(numbers);
				const auto stray = [&](const Color3 &back) {
					return std::max(
						{std::fabs(back.R - light.R),
						 std::fabs(back.G - light.G),
						 std::fabs(back.B - light.B)}
					);
				};
				for (size_t space = 0; space < COLOR_BLEND_SPACE_COUNT; space++) {
					const auto kind = static_cast<ColorBlendSpace>(space);
					worst = std::max(worst, stray(FromBlendSpace(ToBlendSpace(light, kind), kind)));
				}
				worst = std::max(worst, stray(FromOklch(ToOklch(light))));
				// The curve against the C library, which the engine does not use for it.
				const auto library = [](float channel) {
					return channel <= 0.04045f
							   ? channel / 12.92
							   : std::pow((static_cast<double>(channel) + 0.055) / 1.055, 2.4);
				};
				worstCurve = std::max(worstCurve, float(std::fabs(light.R - library(numbers.R))));
				Near(EncodeSrgb(light), numbers, 2e-6f);
			}
		}
	}
	// The published matrices have ten digits and are inverses to about 1e-7.
	CHECK(worst < 3e-6f);
	CHECK(worstCurve < 1e-7f);

	// Beyond the cube: light over 1 comes back, and negative numbers mirror.
	for (size_t space = 0; space < COLOR_BLEND_SPACE_COUNT; space++) {
		const auto kind = static_cast<ColorBlendSpace>(space);
		Near(FromBlendSpace(ToBlendSpace({12.0f, 3.0f, 0.5f}, kind), kind), {12.0f, 3.0f, 0.5f}, 3e-5f);
	}
	CHECK(DecodeSrgb({-0.5f, 0.0f, 0.0f}).R == -DecodeSrgb({0.5f, 0.0f, 0.0f}).R);
}

TEST_CASE("the same bits come out on every platform", "[colorspace]") {
	// Pinned on x86-64 with GCC. They hold elsewhere because only `+ - * /` and
	// `sqrt` are used, with contraction off.
	const Oklch orange = ToOklch({1.0f, 0.25f, 0.01f});
	const Color3 coded = EncodeSrgb({0.2f, 0.5f, 0.9f});
	const Color3 warm = FromTemperature(3000.0f);
	const std::array<uint32_t, 9> bits{
		std::bit_cast<uint32_t>(orange.L),
		std::bit_cast<uint32_t>(orange.C),
		std::bit_cast<uint32_t>(orange.H),
		std::bit_cast<uint32_t>(coded.R),
		std::bit_cast<uint32_t>(coded.G),
		std::bit_cast<uint32_t>(coded.B),
		std::bit_cast<uint32_t>(warm.R),
		std::bit_cast<uint32_t>(warm.G),
		std::bit_cast<uint32_t>(warm.B)
	};
	constexpr std::array<uint32_t, 9> PINNED{
		0x3f3f0c12,
		0x3e35c1a6,
		0x425db38f,
		0x3ef81436,
		0x3f3c405b,
		0x3f746661,
		0x3f800000,
		0x3ef45a6a,
		0x3e1c9431
	};
	CHECK(bits == PINNED);
}

TEST_CASE("a mix keeps its ends, goes the short way round and ignores the hue of a grey", "[colorspace]") {
	const Color3 red = Hex("#ff0000");
	const Color3 blue = Hex("#0000ff");
	for (size_t space = 0; space < COLOR_BLEND_SPACE_COUNT; space++) {
		const auto kind = static_cast<ColorBlendSpace>(space);
		CHECK(MixColors(red, blue, 0.0f, kind) == red);
		CHECK(MixColors(red, blue, 1.0f, kind) == blue);
	}
	CHECK(MixColors(red, blue, 0.25f, ColorBlendSpace::Linear) == red.Lerp(blue, 0.25f));
	// Red at 0 and blue at 2/3: the short way passes magenta, not green.
	Near(MixColors(red, blue, 0.5f, ColorBlendSpace::Hsv), {1.0f, 0.0f, 1.0f}, 1e-4f);
	// Halfway in Oklab is halfway in lightness.
	const float middle = ToOklab(MixColors({}, {1.0f, 1.0f, 1.0f}, 0.5f, ColorBlendSpace::Oklab)).L;
	CHECK(middle == Approx(0.5f).margin(1e-3f));
	// White has no hue, so white to blue stays blue and does not pass through others.
	const Oklch pale = ToOklch(MixColors({1.0f, 1.0f, 1.0f}, blue, 0.5f, ColorBlendSpace::Oklch));
	CHECK(pale.H == Approx(ToOklch(blue).H).margin(0.5f));
}

TEST_CASE("a colour no screen has is brought in with its hue and lightness kept", "[colorspace]") {
	const Color3 wild = FromOklch({0.7f, 0.4f, 150.0f});
	CHECK(wild.R < 0.0f);
	const Color3 fitted = FitGamut(wild);
	for (const float channel : {fitted.R, fitted.G, fitted.B}) {
		CHECK(channel >= 0.0f);
		CHECK(channel <= 1.0f);
	}
	const Oklch held = ToOklch(fitted);
	CHECK(held.L == Approx(0.7f).margin(0.01f));
	CHECK(held.H == Approx(150.0f).margin(1.5f));
	CHECK(held.C > 0.15f);
	CHECK(FitGamut({0.2f, 0.4f, 0.6f}) == Color3{0.2f, 0.4f, 0.6f});
	CHECK(FitGamut({9.0f, 9.0f, 9.0f}) == Color3{1.0f, 1.0f, 1.0f});
}

TEST_CASE("a harmony stands where the hue circle puts it", "[colorspace]") {
	const Color3 base = FitGamut(FromOklch({0.7f, 0.1f, 40.0f}));
	std::array<Color3, 4> colors{};
	HarmonyColors(base, ColorHarmony::Tetradic, colors);
	CHECK(colors[0] == base);
	for (size_t index = 1; index < 4; index++) {
		const Oklch turned = ToOklch(colors[index]);
		CHECK(turned.H == Approx(40.0f + 90.0f * float(index)).margin(1.0f));
		CHECK(turned.L == Approx(0.7f).margin(0.01f));
	}
	std::array<Color3, 12> many{};
	for (size_t kind = 0; kind < COLOR_HARMONY_COUNT; kind++) {
		HarmonyColors(base, static_cast<ColorHarmony>(kind), many);
		for (size_t left = 0; left < many.size(); left++) {
			CHECK(FitGamut(many[left]) == many[left]);
			for (size_t right = left + 1; right < many.size(); right++)
				CHECK(ColorDistance(many[left], many[right]) > 0.01f);
		}
	}
}
