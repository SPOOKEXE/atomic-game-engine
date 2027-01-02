#include <engine/core/types/ColorGradient.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <string>
#include <type_traits>
#include <vector>

TEST_SUITE_ID("engine.core.types.colorgradient")

using Catch::Approx;
using namespace engine::core;

namespace {
	const Color3 RED{1.0f, 0.0f, 0.0f};
	const Color3 GREEN{0.0f, 1.0f, 0.0f};
	const Color3 BLUE{0.0f, 0.0f, 1.0f};

	GradientOptions Plain(GradientShape shape = GradientShape::Linear) {
		GradientOptions options;
		options.Space = ColorBlendSpace::Linear;
		options.Shape = shape;
		return options;
	}

	ColorGradient Three(const GradientOptions &options = {}) {
		const std::array<GradientStop, 3> stops{
			{{0.0f, RED, 1.0f}, {0.25f, GREEN, 0.5f}, {1.0f, BLUE, 0.0f}}
		};
		return ColorGradient::Of(stops, options);
	}

	// The largest difference between two gradients, a hair off every 200th.
	float Apart(const ColorGradient &left, const auto &right) {
		float worst = 0.0f;
		for (int index = 0; index < 200; index++) {
			const float time = (float(index) + 0.37f) / 200.0f;
			const GradientSample a = left.Evaluate(time);
			const GradientSample b = right(time);
			worst = std::max(
				{worst,
				 std::fabs(a.Color.R - b.Color.R),
				 std::fabs(a.Color.G - b.Color.G),
				 std::fabs(a.Color.B - b.Color.B),
				 std::fabs(a.Alpha - b.Alpha)}
			);
		}
		return worst;
	}

	std::string Refused(std::vector<GradientStop> stops) {
		const char *failure = nullptr;
		if (ColorGradient::Make(stops, {}, failure)) return "";
		return failure;
	}
}

TEST_CASE("a gradient is a plain value with no loose bytes", "[colorgradient]") {
	STATIC_REQUIRE(std::is_trivially_copyable_v<ColorGradient>);
	STATIC_REQUIRE(sizeof(ColorGradient) == 16 + GRADIENT_CAPACITY * (20 + 12));
}

TEST_CASE("it answers its stops, what lies between and what lies past the ends", "[colorgradient]") {
	for (size_t space = 0; space < COLOR_BLEND_SPACE_COUNT; space++) {
		GradientOptions options;
		options.Space = static_cast<ColorBlendSpace>(space);
		const ColorGradient gradient = Three(options);
		CHECK(gradient.Evaluate(0.0f).Color == RED);
		CHECK(gradient.Evaluate(0.25f).Color == GREEN);
		CHECK(gradient.Evaluate(1.0f).Color == BLUE);
		CHECK(gradient.Evaluate(0.125f).Alpha == Approx(0.75f));
		const Color3 middle = gradient.Evaluate(0.125f).Color;
		CHECK(ColorDistance(middle, MixColors(RED, GREEN, 0.5f, options.Space)) < 0.01f);
	}

	GradientOptions options = Plain();
	options.Extend = GradientExtend::Repeat;
	const ColorGradient again = Three(options);
	CHECK(again.Evaluate(1.25f).Color == GREEN);
	CHECK(again.Evaluate(-0.75f).Color == GREEN);
	CHECK(again.Evaluate(2.0f).Color == BLUE);
	options.Extend = GradientExtend::Mirror;
	const ColorGradient back = Three(options);
	CHECK(back.Evaluate(1.75f).Color == GREEN);
	CHECK(back.Evaluate(-0.25f).Color == GREEN);
	CHECK(back.Evaluate(2.0f).Color == RED);
	CHECK(Three(Plain()).Evaluate(7.0f).Color == BLUE);
	CHECK(Three(Plain()).Evaluate(-7.0f).Color == RED);
	CHECK(back.Evaluate(std::nanf("")).Color == RED);
	CHECK(back.Evaluate(std::numeric_limits<float>::infinity()).Color == BLUE);

	const ColorGradient step = Three(Plain(GradientShape::Step));
	CHECK(step.Evaluate(0.2499f).Color == RED);
	CHECK(step.Evaluate(0.25f).Color == GREEN);
	CHECK(step.Evaluate(0.999f).Color == GREEN);
	CHECK(step.Evaluate(1.0f).Color == BLUE);

	const ColorGradient smooth = Three(Plain(GradientShape::Smooth));
	CHECK(smooth.Evaluate(0.125f).Color.R == Approx(0.5f));
	CHECK(smooth.Evaluate(0.0625f).Color.G == Approx(0.15625f));

	// Light over 1 is mixed and not cut, and nothing in between outshines both ends.
	const std::array<GradientStop, 2> bright{{{0.0f, {8.0f, 2.0f, 0.5f}}, {1.0f, {0.0f, 0.0f, 4.0f}}}};
	for (size_t space = 0; space < COLOR_BLEND_SPACE_COUNT; space++) {
		options.Space = static_cast<ColorBlendSpace>(space);
		const ColorGradient glow = ColorGradient::Of(bright, options);
		CHECK(glow.Evaluate(0.1f).Color.R > 2.0f);
		for (int index = 0; index <= 50; index++) {
			const Color3 color = glow.Evaluate(float(index) / 50.0f).Color;
			CHECK(std::min({color.R, color.G, color.B}) >= 0.0f);
			CHECK(std::max({color.R, color.G, color.B}) <= 8.0f);
		}
	}
}

TEST_CASE("bad stops are refused with a reason", "[colorgradient]") {
	constexpr float NOT_A_NUMBER = std::numeric_limits<float>::quiet_NaN();
	CHECK(Refused({}) == "a gradient has 1 to 64 stops");
	CHECK(Refused(std::vector<GradientStop>(65)) == "a gradient has 1 to 64 stops");
	CHECK(Refused(std::vector<GradientStop>(64)).empty());
	CHECK(Refused({{1.5f, RED}}) == "a time must be from 0 to 1");
	CHECK(Refused({{NOT_A_NUMBER, RED}}) == "a time must be from 0 to 1");
	CHECK(Refused({{0.5f, RED}, {0.4f, RED}}) == "the stops must be in order of time");
	CHECK(Refused({{0.5f, RED, 1.5f}}) == "an alpha must be from 0 to 1");
	CHECK(Refused({{0.5f, {-0.1f, 0.0f, 0.0f}}}) == "a colour must have channels of 0 or more");
	CHECK(Refused({{0.5f, {0.0f, NOT_A_NUMBER, 0.0f}}}) == "a colour must have channels of 0 or more");
	const char *failure = nullptr;
	CHECK_FALSE(Three().Slice(0.5f, 0.5f, failure));
	CHECK_FALSE(Three().Slice(0.5f, 2.0f, failure));
	CHECK_FALSE(Three().Resample(1, failure));
	CHECK_FALSE(Three().Resample(65, failure));
	CHECK_FALSE(Three().Join(Three(), 1.0f, failure));
	CHECK_FALSE(Three().Shift(NOT_A_NUMBER, failure));
}

TEST_CASE("turning, moving, cutting and joining give what they say at every place", "[colorgradient]") {
	const char *failure = nullptr;
	for (const GradientShape shape : {GradientShape::Linear, GradientShape::Smooth, GradientShape::Step}) {
		for (const ColorBlendSpace space : {ColorBlendSpace::Linear, ColorBlendSpace::Oklab}) {
			GradientOptions options = Plain(shape);
			options.Space = space;
			const ColorGradient gradient = Three(options);
			// A smooth one is cut into straight pieces, and a cut in Oklab may fall on a
			// colour that had to be held inside the screen's range.
			const float room = shape == GradientShape::Smooth ? 0.006f : 4e-3f;

			CHECK(Apart(gradient.Reverse(), [&](float t) { return gradient.Evaluate(1.0f - t); }) < 1e-4f);
			const auto moved = gradient.Shift(0.3f, failure);
			REQUIRE(moved);
			CHECK(Apart(*moved, [&](float t) {
					  return gradient.Evaluate(t < 0.3f ? t + 0.7f : t - 0.3f);
				  }) < room);
			CHECK(*gradient.Shift(2.0f, failure) == gradient);
			const auto part = gradient.Slice(0.1f, 0.6f, failure);
			REQUIRE(part);
			CHECK(Apart(*part, [&](float t) { return gradient.Evaluate(0.1f + t * 0.5f); }) < room);
			const auto both = gradient.Join(*part, 0.4f, failure);
			REQUIRE(both);
			CHECK(Apart(*both, [&](float t) {
					  return t < 0.4f ? gradient.Evaluate(t / 0.4f) : part->Evaluate((t - 0.4f) / 0.6f);
				  }) < room * 1.5f);
			const auto even = gradient.Resample(64, failure);
			REQUIRE(even);
			CHECK(even->Count == 64);
			CHECK(even->Evaluate(1.0f).Color == BLUE);
		}
	}
	// A seam needs room.
	const ColorGradient full = *Three().Resample(64, failure);
	failure = nullptr;
	CHECK_FALSE(full.Shift(0.3f, failure));
	CHECK(std::string(failure) == "the result needs more than 64 stops");
	CHECK(Three().InvertAlpha().Evaluate(0.25f).Alpha == 0.5f);
	CHECK(Three().InvertAlpha().Evaluate(1.0f).Alpha == 1.0f);
}

TEST_CASE("display numbers are the same gradient as an interface reads it", "[colorgradient]") {
	const ColorGradient light = Three();
	const ColorGradient display = light.ToDisplay();
	CHECK(Apart(display, [&](float t) {
			  const GradientSample sample = light.Evaluate(t);
			  return GradientSample{EncodeSrgb(sample.Color), sample.Alpha};
		  }) < 1e-4f);
	CHECK(Apart(display.ToLight(), [&](float t) { return light.Evaluate(t); }) < 1e-4f);
	CHECK(display.ToDisplay() == display);
	CHECK(display.ErrorOf(display.ToColorSequence()) < 0.01f);
}

TEST_CASE("a sequence goes in and out without a change", "[colorgradient]") {
	ColorSequence colors;
	NumberSequence alpha;
	for (uint32_t index = 0; index < SEQUENCE_CAPACITY; index++) {
		const float time = float(index) / float(SEQUENCE_CAPACITY - 1);
		colors.Add({time, {time, 1.0f - time, float(index % 3) * 0.5f}});
		alpha.Add({time * time, float(index % 2)});
	}
	const ColorGradient gradient = GradientFromSequences(colors, &alpha);
	CHECK(Apart(gradient, [&](float t) {
			  return GradientSample{colors.Evaluate(t), alpha.Evaluate(t)};
		  }) < 1e-4f);
	CHECK(gradient.ErrorOf(colors) < 1e-3f);
	CHECK(gradient.ErrorOf(alpha) < 1e-4f);

	// Without the alpha there are 20 stops, and all of them come back.
	CHECK(GradientFromSequences(colors, nullptr).ToColorSequence() == colors);

	// A hard edge in either one stays hard.
	ColorSequence edge;
	edge.Add({0.0f, RED});
	edge.Add({0.5f, RED});
	edge.Add({0.5f, BLUE});
	edge.Add({1.0f, BLUE});
	const ColorGradient hard = GradientFromSequences(edge, nullptr);
	CHECK(hard.Evaluate(0.4999f).Color == RED);
	CHECK(hard.Evaluate(0.5f).Color == BLUE);
	CHECK(hard.ErrorOf(hard.ToColorSequence()) < 1e-4f);
	CHECK(GradientFromSequences(ColorSequence{}, nullptr).Evaluate(0.5f).Color == Color3{1.0f, 1.0f, 1.0f});
}

TEST_CASE("a fitted sequence is closer than an even one and says how far off it is", "[colorgradient]") {
	const auto even = [](const ColorGradient &gradient, uint32_t count) {
		ColorSequence out;
		for (uint32_t index = 0; index < count; index++) {
			const float time = float(index) / float(count - 1);
			out.Add({time, gradient.Evaluate(time).Color});
		}
		return out;
	};
	for (const std::string_view name : GradientNames()) {
		const ColorGradient gradient = *NamedGradient(name);
		for (const uint32_t count : {4u, 8u, 20u}) {
			INFO(name << " with " << count);
			const ColorSequence fitted = gradient.ToColorSequence(count);
			CHECK(fitted.Count <= count);
			CHECK(fitted.Keypoints[0].Time == 0.0f);
			CHECK(fitted.Keypoints[fitted.Count - 1].Time == 1.0f);
			CHECK(gradient.ErrorOf(fitted) <= gradient.ErrorOf(even(gradient, count)) * 1.02f + 1e-4f);
		}
		CHECK(gradient.ErrorOf(gradient.ToColorSequence()) < 0.02f);
	}

	// Against every choice of two inner points out of a fine grid: the fit may be a
	// grid step worse and no more.
	const ColorGradient sunset = *NamedGradient("Sunset");
	float best = 1.0f;
	for (int left = 1; left < 40; left++) {
		for (int right = left + 1; right < 40; right++) {
			ColorSequence tried;
			for (const float time : {0.0f, float(left) / 40.0f, float(right) / 40.0f, 1.0f})
				tried.Add({time, sunset.Evaluate(time).Color});
			best = std::min(best, sunset.ErrorOf(tried));
		}
	}
	CHECK(sunset.ErrorOf(sunset.ToColorSequence(4)) < best * 1.05f);

	// 64 stops of noise into 20, and 64 hard steps into 20.
	for (const GradientShape shape : {GradientShape::Linear, GradientShape::Smooth, GradientShape::Step}) {
		ColorGradient wild = RandomGradient(7, 64);
		GradientOptions options = wild.Options;
		options.Shape = shape;
		wild = wild.With(options);
		const ColorSequence fitted = wild.ToColorSequence();
		CHECK(fitted.Count <= SEQUENCE_CAPACITY);
		INFO("error " << wild.ErrorOf(fitted));
		CHECK(wild.ErrorOf(fitted) < 0.12f);
	}
	const NumberSequence fade = Three(Plain(GradientShape::Smooth)).ToNumberSequence();
	CHECK(Three(Plain(GradientShape::Smooth)).ErrorOf(fade) < 0.005f);
	CHECK(Three().ToNumberSequence().Count == 3);
}

TEST_CASE("the published ramps match their tables", "[colorgradient]") {
	// Rows 127 and 200 of `colormaps.py`, https://github.com/BIDS/colormap (CC0), as
	// matplotlib 3.11.2 ships them. Neither is one of the rows the ramp is built from.
	struct Row {
		std::string_view Name;
		float Time;
		Color3 Numbers;
	};
	const Row rows[] = {
		{"Viridis", 127.0f / 255.0f, {0.128729f, 0.563265f, 0.551229f}},
		{"Magma", 127.0f / 255.0f, {0.709962f, 0.212797f, 0.477201f}},
		{"Inferno", 127.0f / 255.0f, {0.729909f, 0.212759f, 0.333861f}},
		{"Plasma", 127.0f / 255.0f, {0.794549f, 0.27577f, 0.473117f}},
		{"Viridis", 0.0f, {0.267004f, 0.004874f, 0.329415f}},
		{"Plasma", 1.0f, {0.940015f, 0.975158f, 0.131326f}},
	};
	for (const Row &row : rows) {
		INFO(row.Name << " at " << row.Time);
		const Color3 numbers = NamedGradient(row.Name)->ToDisplay().Evaluate(row.Time).Color;
		CHECK(numbers.R == Approx(row.Numbers.R).margin(0.01f));
		CHECK(numbers.G == Approx(row.Numbers.G).margin(0.01f));
		CHECK(numbers.B == Approx(row.Numbers.B).margin(0.01f));
	}
	CHECK_FALSE(NamedGradient("viridis"));
	CHECK(GradientNames().size() == 19);
}

TEST_CASE("the makers give good gradients that repeat", "[colorgradient]") {
	// Quilez's first palette, `0.5 + 0.5 cos(2 pi (t + (0, .33, .67)))`, at a few places.
	const ColorGradient cosine =
		GradientFromCosine({0.5f, 0.5f, 0.5f}, {0.5f, 0.5f, 0.5f}, {1.0f, 1.0f, 1.0f}, {0.0f, 0.33f, 0.67f});
	for (const float time : {0.0f, 0.21f, 0.5f, 0.83f}) {
		const Color3 numbers = cosine.ToDisplay().Evaluate(time).Color;
		const auto wanted = [&](float shift) { return 0.5 + 0.5 * std::cos(6.283185307 * (time + shift)); };
		CHECK(numbers.R == Approx(wanted(0.0f)).margin(3e-3));
		CHECK(numbers.G == Approx(wanted(0.33f)).margin(3e-3));
		CHECK(numbers.B == Approx(wanted(0.67f)).margin(3e-3));
	}
	CHECK(GradientFromTemperature(1500.0f, 9000.0f).Evaluate(0.0f).Color == FromTemperature(1500.0f));
	CHECK(
		ColorDistance(
			GradientFromTemperature(1500.0f, 9000.0f).Evaluate(1.0f).Color, FromTemperature(9000.0f)
		) < 1e-3f
	);
	CHECK(GradientFromHarmony(RED, ColorHarmony::Triadic).Count == 3);
	CHECK(GradientFromHarmony(RED, ColorHarmony::Triadic, 9).Count == 9);
	CHECK(GradientFromHarmony(RED, ColorHarmony::Complementary, 1).Count == 1);

	CHECK(RandomGradient(42) == RandomGradient(42));
	CHECK_FALSE(RandomGradient(42) == RandomGradient(43));
	for (uint32_t seed = 0; seed < 300; seed++) {
		const ColorGradient random = RandomGradient(seed, 2 + seed % 20);
		const float first = ToOklab(random.Evaluate(0.0f).Color).L;
		const float last = ToOklab(random.Evaluate(1.0f).Color).L;
		CHECK(std::fabs(last - first) > 0.2f);
	}
}

TEST_CASE("bytes are the samples at pixel centres", "[colorgradient]") {
	std::array<uint8_t, 4 * 4> bytes{};
	ColorGradient::Of(
		std::array<GradientStop, 2>{{{0.0f, {}, 0.0f}, {1.0f, {1.0f, 2.0f, 0.5f}, 1.0f}}}, Plain()
	)
		.WriteBytes(bytes);
	CHECK(bytes[0] == 32);
	CHECK(bytes[1] == 64);
	CHECK(bytes[3] == 32);
	CHECK(bytes[12] == 223);
	CHECK(bytes[13] == 255);
	CHECK(bytes[14] == 112);
}
