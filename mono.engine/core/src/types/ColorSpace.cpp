#include <engine/core/types/ColorSpace.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>

namespace engine::core {

	namespace {
		constexpr double PI = 3.14159265358979323846;

		// Under this chroma or saturation a hue says nothing.
		constexpr float GREY = 1e-4f;

		// The cube root, within a float's last bit. The first guess divides the
		// exponent by three, and each of Halley's steps triples the good digits.
		double CubeRoot(double value) {
			const double size = std::fabs(value);
			if (!(size > 1e-36)) return 0.0;
			const auto bits = std::bit_cast<uint32_t>(static_cast<float>(size));
			double root = std::bit_cast<float>(bits / 3 + 709921077u);
			for (int step = 0; step < 3; step++) {
				const double cube = root * root * root;
				root *= (cube + size + size) / (cube + cube + size);
			}
			return value < 0.0 ? -root : root;
		}

		// The fifth root of a positive number, by Newton from the same kind of guess.
		double FifthRoot(double value) {
			const auto bits = std::bit_cast<uint32_t>(static_cast<float>(value));
			double root = std::bit_cast<float>(bits / 5 + 852282573u);
			for (int step = 0; step < 5; step++) {
				const double square = root * root;
				root = 0.8 * root + 0.2 * value / (square * square);
			}
			return root;
		}

		float Encode(float channel) {
			const double size = std::fabs(static_cast<double>(channel));
			double coded = 12.92 * size;
			if (size > 0.0031308) {
				// To the power 1/2.4, which is the twelfth root five times over.
				const double twelfth = std::sqrt(std::sqrt(CubeRoot(size)));
				const double square = twelfth * twelfth;
				coded = 1.055 * (square * square * twelfth) - 0.055;
			}
			return static_cast<float>(channel < 0.0f ? -coded : coded);
		}

		float Decode(float channel) {
			const double size = std::fabs(static_cast<double>(channel));
			double light = size / 12.92;
			if (size > 0.04045) {
				// To the power 2.4: the square, times the fifth root squared.
				const double base = (size + 0.055) / 1.055;
				const double fifth = FifthRoot(base);
				light = base * base * fifth * fifth;
			}
			return static_cast<float>(channel < 0.0f ? -light : light);
		}

		// Cosine and sine of an angle in turns. Taylor series over an eighth of a turn.
		void CosineSine(double turns, double &cosine, double &sine) {
			const double quarters = std::floor(turns * 4.0 + 0.5);
			const double angle = (turns - quarters * 0.25) * 2.0 * PI;
			const double square = angle * angle;
			const double c =
				1.0 - square / 2.0 *
						  (1.0 - square / 12.0 *
									 (1.0 - square / 30.0 * (1.0 - square / 56.0 * (1.0 - square / 90.0))));
			const double s =
				angle * (1.0 - square / 6.0 *
								   (1.0 - square / 20.0 *
											  (1.0 - square / 42.0 *
														 (1.0 - square / 72.0 * (1.0 - square / 110.0)))));
			switch (static_cast<int>(quarters - 4.0 * std::floor(quarters / 4.0))) {
			case 0:
				cosine = c, sine = s;
				break;
			case 1:
				cosine = -s, sine = c;
				break;
			case 2:
				cosine = -c, sine = -s;
				break;
			default:
				cosine = s, sine = -c;
				break;
			}
		}

		// The direction of a point seen from the origin, in turns from 0 to 1.
		double TurnsOf(double x, double y) {
			const double across = std::fabs(x);
			const double up = std::fabs(y);
			const double wide = std::max(across, up);
			if (!(wide > 0.0)) return 0.0;
			double ratio = std::min(across, up) / wide;
			// Past an eighth of a right angle the series is slow, so it is asked for the rest.
			const bool far = ratio > 0.41421356237309503;
			if (far) ratio = (ratio - 1.0) / (ratio + 1.0);
			const double square = ratio * ratio;
			double sum = 0.0;
			for (int power = 25; power >= 1; power -= 2)
				sum = 1.0 / power - square * sum;
			double angle = ratio * sum + (far ? PI / 4.0 : 0.0);
			if (up > across) angle = PI / 2.0 - angle;
			if (x < 0.0) angle = PI - angle;
			if (y < 0.0) angle = 2.0 * PI - angle;
			const double turns = angle / (2.0 * PI);
			return turns >= 1.0 ? 0.0 : turns;
		}

		float Wrap(float turns) {
			const float wrapped = turns - std::floor(turns);
			return wrapped >= 1.0f ? 0.0f : wrapped;
		}

		// Oklch with the hue in turns, which is what a mix works with.
		BlendNumbers ToChroma(const Color3 &light) {
			const Oklab lab = ToOklab(light);
			const double a = lab.A;
			const double b = lab.B;
			const auto chroma = static_cast<float>(std::sqrt(a * a + b * b));
			if (chroma < GREY) return {lab.L, chroma, 0.0f};
			const auto turns = static_cast<float>(TurnsOf(a, b));
			return {lab.L, chroma, turns >= 1.0f ? 0.0f : turns};
		}

		Color3 FromChroma(float lightness, float chroma, double turns) {
			double cosine = 1.0;
			double sine = 0.0;
			CosineSine(turns, cosine, sine);
			return FromOklab(
				{lightness, static_cast<float>(chroma * cosine), static_cast<float>(chroma * sine)}
			);
		}

		bool InGamut(const Color3 &colour) {
			// A hair of room, or the corners of the cube would not count as inside.
			constexpr float ROOM = 1e-4f;
			const auto inside = [](float channel) { return channel >= -ROOM && channel <= 1.0f + ROOM; };
			return inside(colour.R) && inside(colour.G) && inside(colour.B);
		}

		Color3 Clamped(const Color3 &colour) {
			return {
				std::clamp(colour.R, 0.0f, 1.0f),
				std::clamp(colour.G, 0.0f, 1.0f),
				std::clamp(colour.B, 0.0f, 1.0f)
			};
		}
	}

	std::string_view Describe(ColorBlendSpace space) {
		switch (space) {
		case ColorBlendSpace::Linear:
			return "Linear";
		case ColorBlendSpace::Srgb:
			return "Srgb";
		case ColorBlendSpace::Hsv:
			return "Hsv";
		case ColorBlendSpace::Oklab:
			return "Oklab";
		case ColorBlendSpace::Oklch:
			return "Oklch";
		}
		return "";
	}

	std::string_view Describe(ColorHarmony harmony) {
		switch (harmony) {
		case ColorHarmony::Complementary:
			return "Complementary";
		case ColorHarmony::Analogous:
			return "Analogous";
		case ColorHarmony::Triadic:
			return "Triadic";
		case ColorHarmony::SplitComplementary:
			return "SplitComplementary";
		case ColorHarmony::Tetradic:
			return "Tetradic";
		case ColorHarmony::Monochromatic:
			return "Monochromatic";
		}
		return "";
	}

	Color3 EncodeSrgb(const Color3 &light) {
		return {Encode(light.R), Encode(light.G), Encode(light.B)};
	}

	Color3 DecodeSrgb(const Color3 &numbers) {
		return {Decode(numbers.R), Decode(numbers.G), Decode(numbers.B)};
	}

	// Björn Ottosson's matrices for linear sRGB, in the public domain:
	// https://bottosson.github.io/posts/oklab/
	Oklab ToOklab(const Color3 &c) {
		const double l = CubeRoot(0.4122214708 * c.R + 0.5363325363 * c.G + 0.0514459929 * c.B);
		const double m = CubeRoot(0.2119034982 * c.R + 0.6806995451 * c.G + 0.1073969566 * c.B);
		const double s = CubeRoot(0.0883024619 * c.R + 0.2817188376 * c.G + 0.6299787005 * c.B);
		return {
			static_cast<float>(0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s),
			static_cast<float>(1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s),
			static_cast<float>(0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s),
		};
	}

	Color3 FromOklab(const Oklab &lab) {
		const double l = lab.L + 0.3963377774 * lab.A + 0.2158037573 * lab.B;
		const double m = lab.L - 0.1055613458 * lab.A - 0.0638541728 * lab.B;
		const double s = lab.L - 0.0894841775 * lab.A - 1.2914855480 * lab.B;
		const double l3 = l * l * l;
		const double m3 = m * m * m;
		const double s3 = s * s * s;
		return {
			static_cast<float>(4.0767416621 * l3 - 3.3077115913 * m3 + 0.2309699292 * s3),
			static_cast<float>(-1.2684380046 * l3 + 2.6097574011 * m3 - 0.3413193965 * s3),
			static_cast<float>(-0.0041960863 * l3 - 0.7034186147 * m3 + 1.7076147010 * s3),
		};
	}

	Oklch ToOklch(const Color3 &light) {
		const BlendNumbers numbers = ToChroma(light);
		const float degrees = numbers.Z * 360.0f;
		return {numbers.X, numbers.Y, degrees >= 360.0f ? 0.0f : degrees};
	}

	Color3 FromOklch(const Oklch &lch) {
		return FromChroma(lch.L, lch.C, static_cast<double>(lch.H) / 360.0);
	}

	Color3 FitGamut(const Color3 &light) {
		if (InGamut(light)) return Clamped(light);
		const Oklab lab = ToOklab(light);
		if (lab.L <= 0.0f) return {0.0f, 0.0f, 0.0f};
		if (lab.L >= 1.0f) return {1.0f, 1.0f, 1.0f};
		float inside = 0.0f;
		float outside = 1.0f;
		for (int step = 0; step < 16; step++) {
			const float middle = (inside + outside) * 0.5f;
			(InGamut(FromOklab({lab.L, lab.A * middle, lab.B * middle})) ? inside : outside) = middle;
		}
		return Clamped(FromOklab({lab.L, lab.A * inside, lab.B * inside}));
	}

	Color3 FromTemperature(float kelvin) {
		const double t =
			kelvin >= COOLEST_KELVIN ? std::min(kelvin, HOTTEST_KELVIN) : static_cast<double>(COOLEST_KELVIN);
		// Where the locus runs in the CIE 1960 diagram, then xy, then XYZ with Y as 1.
		const double u = (0.860117757 + 1.54118254e-4 * t + 1.28641212e-7 * t * t) /
						 (1.0 + 8.42420235e-4 * t + 7.08145163e-7 * t * t);
		const double v = (0.317398726 + 4.22806245e-5 * t + 4.20481691e-8 * t * t) /
						 (1.0 - 2.89741816e-5 * t + 1.61456053e-7 * t * t);
		const double x = 3.0 * u / (2.0 * u - 8.0 * v + 4.0);
		const double y = 2.0 * v / (2.0 * u - 8.0 * v + 4.0);
		const double bigX = x / y;
		const double bigZ = (1.0 - x - y) / y;
		// XYZ to linear sRGB, from CSS Color 4. A cool body is redder than sRGB can show,
		// so its blue would be negative.
		const double r = 3.2409699419 * bigX - 1.5373831776 - 0.4986107603 * bigZ;
		const double g = -0.9692436363 * bigX + 1.8759675015 + 0.0415550574 * bigZ;
		const double b = std::max(0.0556300797 * bigX - 0.2039769589 + 1.0569715142 * bigZ, 0.0);
		const double high = std::max({r, g, b});
		return {
			static_cast<float>(std::max(r, 0.0) / high),
			static_cast<float>(std::max(g, 0.0) / high),
			static_cast<float>(b / high)
		};
	}

	float RelativeLuminance(const Color3 &light) {
		const Color3 held = Clamped(light);
		return 0.2126f * held.R + 0.7152f * held.G + 0.0722f * held.B;
	}

	float ContrastRatio(const Color3 &left, const Color3 &right) {
		const float a = RelativeLuminance(left) + 0.05f;
		const float b = RelativeLuminance(right) + 0.05f;
		return std::max(a, b) / std::min(a, b);
	}

	BlendNumbers ToBlendSpace(const Color3 &light, ColorBlendSpace space) {
		switch (space) {
		case ColorBlendSpace::Linear:
			break;
		case ColorBlendSpace::Srgb: {
			const Color3 coded = EncodeSrgb(light);
			return {coded.R, coded.G, coded.B};
		}
		case ColorBlendSpace::Hsv: {
			// `ToHSV` holds the channels to 1, so a brighter light is scaled first.
			const float over = std::max({1.0f, light.R, light.G, light.B});
			BlendNumbers out;
			(light * (1.0f / over)).ToHSV(out.X, out.Y, out.Z);
			out.Z *= over;
			return out;
		}
		case ColorBlendSpace::Oklab: {
			const Oklab lab = ToOklab(light);
			return {lab.L, lab.A, lab.B};
		}
		case ColorBlendSpace::Oklch:
			return ToChroma(light);
		}
		return {light.R, light.G, light.B};
	}

	Color3 FromBlendSpace(const BlendNumbers &numbers, ColorBlendSpace space) {
		switch (space) {
		case ColorBlendSpace::Linear:
			break;
		case ColorBlendSpace::Srgb:
			return DecodeSrgb({numbers.X, numbers.Y, numbers.Z});
		case ColorBlendSpace::Hsv: {
			const float over = std::max(1.0f, numbers.Z);
			return Color3::FromHSV(numbers.X, numbers.Y, numbers.Z / over) * over;
		}
		case ColorBlendSpace::Oklab:
			return FromOklab({numbers.X, numbers.Y, numbers.Z});
		case ColorBlendSpace::Oklch:
			return FromChroma(numbers.X, numbers.Y, numbers.Z);
		}
		return {numbers.X, numbers.Y, numbers.Z};
	}

	BlendNumbers
	MixBlendNumbers(const BlendNumbers &from, const BlendNumbers &to, float alpha, ColorBlendSpace space) {
		const auto mix = [alpha](float a, float b) { return a + (b - a) * alpha; };
		const auto mixHue = [&](float a, float b, bool fromGrey, bool toGrey) {
			if (fromGrey) a = b;
			if (toGrey) b = a;
			float way = b - a;
			if (way > 0.5f) way -= 1.0f;
			if (way < -0.5f) way += 1.0f;
			return Wrap(a + way * alpha);
		};
		if (space == ColorBlendSpace::Hsv) {
			return {
				mixHue(from.X, to.X, from.Y < GREY || from.Z <= 0.0f, to.Y < GREY || to.Z <= 0.0f),
				mix(from.Y, to.Y),
				mix(from.Z, to.Z)
			};
		}
		if (space == ColorBlendSpace::Oklch) {
			return {
				mix(from.X, to.X),
				mix(from.Y, to.Y),
				mixHue(from.Z, to.Z, from.Y < GREY, to.Y < GREY),
			};
		}
		return {mix(from.X, to.X), mix(from.Y, to.Y), mix(from.Z, to.Z)};
	}

	Color3 MixColors(const Color3 &from, const Color3 &to, float alpha, ColorBlendSpace space) {
		if (space == ColorBlendSpace::Linear) return from.Lerp(to, alpha);
		if (alpha == 0.0f) return from;
		if (alpha == 1.0f) return to;
		const Color3 mixed = FromBlendSpace(
			MixBlendNumbers(ToBlendSpace(from, space), ToBlendSpace(to, space), alpha, space), space
		);
		return {std::max(mixed.R, 0.0f), std::max(mixed.G, 0.0f), std::max(mixed.B, 0.0f)};
	}

	namespace {
		// Where each harmony stands on the hue circle, in turns from the base.
		std::span<const float> HarmonyTurns(ColorHarmony harmony) {
			static constexpr std::array COMPLEMENTARY{0.0f, 0.5f};
			static constexpr std::array ANALOGOUS{0.0f, 1.0f / 12.0f, -1.0f / 12.0f};
			static constexpr std::array TRIADIC{0.0f, 1.0f / 3.0f, 2.0f / 3.0f};
			static constexpr std::array SPLIT{0.0f, 5.0f / 12.0f, 7.0f / 12.0f};
			static constexpr std::array TETRADIC{0.0f, 0.25f, 0.5f, 0.75f};
			static constexpr std::array ONE{0.0f};
			switch (harmony) {
			case ColorHarmony::Complementary:
				return COMPLEMENTARY;
			case ColorHarmony::Analogous:
				return ANALOGOUS;
			case ColorHarmony::Triadic:
				return TRIADIC;
			case ColorHarmony::SplitComplementary:
				return SPLIT;
			case ColorHarmony::Tetradic:
				return TETRADIC;
			case ColorHarmony::Monochromatic:
				return ONE;
			}
			return ONE;
		}
	}

	size_t HarmonySize(ColorHarmony harmony) {
		return harmony == ColorHarmony::Monochromatic ? 5 : HarmonyTurns(harmony).size();
	}

	void HarmonyColors(const Color3 &base, ColorHarmony harmony, std::span<Color3> out) {
		if (out.empty()) return;
		const BlendNumbers lch = ToChroma(base);
		out[0] = base;
		if (harmony == ColorHarmony::Monochromatic) {
			// The base, then the rest of the way from dark to light in even steps.
			for (size_t index = 1; index < out.size(); index++) {
				const float lightness = 0.25f + 0.7f * static_cast<float>(index - 1) /
													static_cast<float>(std::max<size_t>(out.size() - 2, 1));
				out[index] = FitGamut(FromChroma(lightness, lch.Y, lch.Z));
			}
			return;
		}
		const std::span<const float> turns = HarmonyTurns(harmony);
		for (size_t index = 1; index < out.size(); index++) {
			// Every round past the first is one step lighter, and the next one darker.
			const size_t round = index / turns.size();
			const float step = 0.12f * static_cast<float>((round + 1) / 2) * (round % 2 == 0 ? -1.0f : 1.0f);
			const float lightness = std::clamp(lch.X + step, 0.1f, 0.97f);
			out[index] = FitGamut(
				FromChroma(round == 0 ? lch.X : lightness, lch.Y, lch.Z + turns[index % turns.size()])
			);
		}
	}

	float CosineOfTurns(float turns) {
		if (!std::isfinite(turns)) return 1.0f;
		double cosine = 1.0;
		double sine = 0.0;
		CosineSine(turns, cosine, sine);
		return static_cast<float>(cosine);
	}

	float ColorDistance(const Color3 &left, const Color3 &right) {
		const Oklab a = ToOklab(left);
		const Oklab b = ToOklab(right);
		const double l = a.L - b.L;
		const double x = a.A - b.A;
		const double y = a.B - b.B;
		return static_cast<float>(std::sqrt(l * l + x * x + y * y));
	}
}
