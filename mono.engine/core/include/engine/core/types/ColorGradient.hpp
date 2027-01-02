#pragma once

// A colour and its alpha along a span from 0 to 1: the `ColorGradient` value type
// scripts build, and what Studio's gradient editor edits.
//
// It is what a `ColorSequence` cannot be: up to 64 stops, alpha beside the colour,
// a mix that looks even, smooth or hard steps, and a rule for what lies past the
// ends. `ToColorSequence` makes one for a property, with at most 20 stops.
//
// A fixed-size value, like `Spline`: trivially copyable, no padding, the unused
// tail zeroed, and immutable once `Make` has built it.
//
// The numbers of a stop are light, as `Color3.hpp` says. `Display` says they are
// sRGB numbers instead, which is what an interface and a picture hold. Then they
// are still mixed as light, and answered as sRGB numbers.
//
// @tier L1 · shared

#include <engine/core/types/Color3.hpp>
#include <engine/core/types/ColorSpace.hpp>
#include <engine/core/types/Sequence.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace engine::core {

	// The most stops a gradient holds.
	inline constexpr uint32_t GRADIENT_CAPACITY = 64;

	// How a gradient goes from one stop to the next. The ordinal of `Enum.GradientShape`.
	//
	// @since v0.29
	enum class GradientShape : uint8_t {
		Linear,
		// Slow at each stop and fast between them.
		Smooth,
		// Each stop holds its colour until the next one.
		Step,
	};
	inline constexpr size_t GRADIENT_SHAPE_COUNT = 3;

	// What a gradient answers outside 0 to 1. The ordinal of `Enum.GradientExtend`.
	//
	// @since v0.29
	enum class GradientExtend : uint8_t {
		Clamp,
		// Starts again.
		Repeat,
		// Runs back and forth.
		Mirror,
	};
	inline constexpr size_t GRADIENT_EXTEND_COUNT = 3;

	std::string_view Describe(GradientShape shape);
	std::string_view Describe(GradientExtend extend);

	struct GradientStop {
		float Time = 0.0f;
		Color3 Color;
		float Alpha = 1.0f;

		bool operator==(const GradientStop &) const = default;
	};

	struct GradientOptions {
		ColorBlendSpace Space = ColorBlendSpace::Oklab;
		GradientShape Shape = GradientShape::Linear;
		GradientExtend Extend = GradientExtend::Clamp;
		bool Display = false;

		bool operator==(const GradientOptions &) const = default;
	};

	// The colour and the alpha at one place.
	struct GradientSample {
		Color3 Color;
		float Alpha = 1.0f;
	};

	// @since v0.29
	struct ColorGradient {
		GradientOptions Options;
		uint32_t Count = 0;
		// The brightest channel of any stop, and 1 at least. A mix never passes it.
		float Ceiling = 1.0f;
		uint32_t Reserved = 0;
		// Ascending in time. Two stops of one time are a hard edge.
		std::array<GradientStop, GRADIENT_CAPACITY> Stops{};
		// Each stop in the blend space, so a sample does not convert it again.
		std::array<BlendNumbers, GRADIENT_CAPACITY> Mixed{};

		// A gradient, or nullopt with `failure` set: no stop or over 64, a number
		// that is not finite, a time or an alpha outside 0 to 1, a negative channel,
		// or a stop before the one in front of it.
		static std::optional<ColorGradient>
		Make(std::span<const GradientStop> stops, const GradientOptions &options, const char *&failure);

		// As `Make` from stops that are known to be good. One colour everywhere when they are not.
		static ColorGradient Of(std::span<const GradientStop> stops, const GradientOptions &options = {});

		std::span<const GradientStop> Used() const {
			return {Stops.data(), Count};
		}

		// The gradient at `time`. Exactly on a hard edge it is the later colour.
		GradientSample Evaluate(float time) const;

		// The same gradient under other options. The stops keep their numbers.
		ColorGradient With(const GradientOptions &options) const;

		// The same look with the numbers an interface or a picture needs, and back to
		// light. Nothing happens when they are already of that kind.
		ColorGradient ToDisplay() const;
		ColorGradient ToLight() const;

		// What stood at `t` stands at `1 - t`.
		ColorGradient Reverse() const;

		// Each alpha `a` becomes `1 - a`, which is a transparency.
		ColorGradient InvertAlpha() const;

		// Moved right by `amount` with the end coming round to the start, or nullopt
		// with `failure` set when the seam needs more stops than there are.
		std::optional<ColorGradient> Shift(float amount, const char *&failure) const;

		// The part from `from` to `to`, stretched over the whole span.
		std::optional<ColorGradient> Slice(float from, float to, const char *&failure) const;

		// `count` stops evenly spaced, 2 to 64. A hard edge between two of them turns into a ramp.
		std::optional<ColorGradient> Resample(uint32_t count, const char *&failure) const;

		// This one until `at` and `other` after it, with a hard edge where they differ.
		std::optional<ColorGradient> Join(const ColorGradient &other, float at, const char *&failure) const;

		// The nearest sequence of at most `maximum` stops, 2 to 20. The stops lie where
		// the largest visible difference comes out least. Exact when the gradient mixes
		// linearly and has few enough. Ask `ErrorOf` how far off it is.
		ColorSequence ToColorSequence(uint32_t maximum = SEQUENCE_CAPACITY) const;

		// The same for the alpha alone.
		NumberSequence ToNumberSequence(uint32_t maximum = SEQUENCE_CAPACITY) const;

		// The largest visible difference between this and a sequence, as
		// `ColorDistance` measures it: under 0.02 nobody sees it.
		float ErrorOf(const ColorSequence &sequence) const;

		// The largest difference between the alpha and a sequence.
		float ErrorOf(const NumberSequence &sequence) const;

		// RGBA bytes, one pixel for each four of `out`, sampled at pixel centres and
		// held to 0 to 1. The numbers are written as they are: call `ToDisplay` first
		// for a picture that is read as sRGB.
		void WriteBytes(std::span<uint8_t> out) const;

		// Compares the options and the stops in use.
		bool operator==(const ColorGradient &other) const;
	};

	// A sequence as a gradient that gives the same colours everywhere, and the alpha
	// of a second sequence. Never fails: 20 stops of each need 40 at most. An empty
	// sequence counts as white, and as opaque.
	ColorGradient GradientFromSequences(const ColorSequence &colors, const NumberSequence *alpha);

	// `a + b * cos(2 pi (c t + d))` for each channel, held to 0 to 1 and read as sRGB
	// numbers. Inigo Quilez's palettes: https://iquilezles.org/articles/palettes/
	// A palette over three turns long loses detail between the 64 stops.
	ColorGradient GradientFromCosine(
		const std::array<float, 3> &a,
		const std::array<float, 3> &b,
		const std::array<float, 3> &c,
		const std::array<float, 3> &d
	);

	// What glowing matter goes through from one temperature to another, in kelvin.
	// Even in reciprocal temperature, which is how an eye tells them apart.
	ColorGradient GradientFromTemperature(float from, float to);

	// `HarmonyColors` evenly spaced. `count` 0 is the harmony's own number.
	ColorGradient GradientFromHarmony(const Color3 &base, ColorHarmony harmony, uint32_t count = 0);

	// A gradient of `count` colours (2 to 64) that goes from dark to light or back
	// while its hue wanders. The same seed gives the same one for ever.
	ColorGradient RandomGradient(uint32_t seed, uint32_t count = 5);

	// The gradients that have a name, in the order a list shows them.
	std::span<const std::string_view> GradientNames();

	// A gradient by its name, or nullopt. Exact spelling.
	std::optional<ColorGradient> NamedGradient(std::string_view name);
}
