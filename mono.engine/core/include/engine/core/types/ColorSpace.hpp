#pragma once

// Other ways to write a `Color3`: sRGB numbers, Oklab, Oklch, a temperature. And
// what needs them: mixing in a named space, contrast, harmonies.
//
// A `Color3` is light here, as `Color3.hpp` says. A picture, an interface and a
// palette on a web page hold sRGB numbers instead, which `EncodeSrgb` and
// `DecodeSrgb` turn into light and back.
//
// Every root and angle is worked out from `+ - * /` and `sqrt`, without the C
// library, so the same colour comes out bit for bit on every platform.
//
// @tier L1 · shared

#include <engine/core/types/Color3.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace engine::core {

	// What stays the same while two colours are mixed.
	//
	// The order is the ordinal of `Enum.ColorBlendSpace`.
	//
	// @since v0.29
	enum class ColorBlendSpace : uint8_t {
		// Light, as `Color3::Lerp` and `ColorSequence` mix.
		Linear,
		// sRGB numbers, as a picture editor mixes.
		Srgb,
		// Hue, saturation and value as `Color3::ToHSV` gives them, the short way round.
		Hsv,
		// Halfway looks halfway.
		Oklab,
		// As `Oklab`, and the colours in between stay as strong as the ends.
		Oklch,
	};
	inline constexpr size_t COLOR_BLEND_SPACE_COUNT = 5;

	// Colours that suit one colour, by where they stand on the Oklch hue circle.
	//
	// The order is the ordinal of `Enum.ColorHarmony`.
	//
	// @since v0.29
	enum class ColorHarmony : uint8_t {
		Complementary,
		Analogous,
		Triadic,
		SplitComplementary,
		Tetradic,
		// One hue from dark to light.
		Monochromatic,
	};
	inline constexpr size_t COLOR_HARMONY_COUNT = 6;

	std::string_view Describe(ColorBlendSpace space);
	std::string_view Describe(ColorHarmony harmony);

	// A colour by how light it looks (0 to 1) and how far it leans to red (`A`) and
	// yellow (`B`), about -0.4 to 0.4. Björn Ottosson's Oklab.
	//
	// @since v0.29
	struct Oklab {
		float L = 0.0f;
		float A = 0.0f;
		float B = 0.0f;
	};

	// Oklab by chroma and hue.
	//
	// @since v0.29
	struct Oklch {
		float L = 0.0f;
		// 0 for a grey, and about 0.32 at most in sRGB.
		float C = 0.0f;
		// Degrees in `[0, 360)`, as CSS writes it. 0 for a grey.
		float H = 0.0f;
	};

	// The numbers a picture stores for light, by the sRGB curve of IEC 61966-2-1.
	// Nothing is clamped: a negative channel mirrors, and one over 1 goes on.
	Color3 EncodeSrgb(const Color3 &light);

	// The light that sRGB numbers stand for. The inverse of `EncodeSrgb`.
	Color3 DecodeSrgb(const Color3 &numbers);

	Oklab ToOklab(const Color3 &light);
	// May leave the channels negative or over 1: not every Oklab is a colour a
	// screen has. See `FitGamut`.
	Color3 FromOklab(const Oklab &lab);
	Oklch ToOklch(const Color3 &light);
	// As `FromOklab`. Any hue, which wraps.
	Color3 FromOklch(const Oklch &lch);

	// The colour of the same lightness and hue whose channels are all in `[0, 1]`:
	// chroma goes down until they are. Black or white when the lightness is out of range.
	Color3 FitGamut(const Color3 &light);

	// What a black body glows like at a temperature, with its strongest channel 1.
	//
	// Krystek's rational fit of the Planckian locus (Color Research & Application
	// 10, 1985), which holds from 1000 to 15000 kelvin. Outside it the ends answer.
	inline constexpr float COOLEST_KELVIN = 1000.0f;
	inline constexpr float HOTTEST_KELVIN = 15000.0f;
	Color3 FromTemperature(float kelvin);

	// How bright light looks next to white, 0 to 1. Channels are held to `[0, 1]`.
	float RelativeLuminance(const Color3 &light);

	// WCAG 2 contrast of two lights, from 1 (none) to 21 (black on white). Text
	// needs 4.5, and large text 3.
	float ContrastRatio(const Color3 &left, const Color3 &right);

	// The three numbers a colour is mixed by in one space. Hues are turns, 0 to 1.
	struct BlendNumbers {
		float X = 0.0f;
		float Y = 0.0f;
		float Z = 0.0f;
	};
	BlendNumbers ToBlendSpace(const Color3 &light, ColorBlendSpace space);
	Color3 FromBlendSpace(const BlendNumbers &numbers, ColorBlendSpace space);

	// Mixes the numbers of two colours of one space. A hue goes the short way
	// round, and a grey has no hue of its own: it takes that of the other.
	BlendNumbers
	MixBlendNumbers(const BlendNumbers &from, const BlendNumbers &to, float alpha, ColorBlendSpace space);

	// `from` moved toward `to` by `alpha` in one space. `Linear` is `Color3::Lerp`
	// and extrapolates; the others never answer with a negative channel.
	Color3 MixColors(const Color3 &from, const Color3 &to, float alpha, ColorBlendSpace space);

	// How many colours `HarmonyColors` gives when nobody says.
	size_t HarmonySize(ColorHarmony harmony);

	// Fills `out` with colours that suit `base`, which is the first one. Past the
	// harmony's own hues they repeat lighter and darker.
	void HarmonyColors(const Color3 &base, ColorHarmony harmony, std::span<Color3> out);

	// The cosine of an angle in turns, the same on every platform.
	float CosineOfTurns(float turns);

	// How different two lights look: the distance in Oklab. About 0.02 is the
	// least anybody sees, and black to white is 1.
	float ColorDistance(const Color3 &left, const Color3 &right);
}
