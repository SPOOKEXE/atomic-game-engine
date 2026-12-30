#include "Seeds.hpp"

#include <engine/vegetation/Colour.hpp>

#include <algorithm>
#include <cmath>

namespace engine::vegetation {

	namespace {
		using core::Color3;
		using core::Vector3;

		// Björn Ottosson's matrices for linear sRGB: https://bottosson.github.io/posts/oklab/
		Vector3 ToOklab(const Color3 &c) {
			const float l = std::cbrt(0.4122214708f * c.R + 0.5363325363f * c.G + 0.0514459929f * c.B);
			const float m = std::cbrt(0.2119034982f * c.R + 0.6806995451f * c.G + 0.1073969566f * c.B);
			const float s = std::cbrt(0.0883024619f * c.R + 0.2817188376f * c.G + 0.6299787005f * c.B);
			return {
				0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s,
				1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s,
				0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s
			};
		}

		Color3 FromOklab(const Vector3 &lab) {
			const float l = lab.X + 0.3963377774f * lab.Y + 0.2158037573f * lab.Z;
			const float m = lab.X - 0.1055613458f * lab.Y - 0.0638541728f * lab.Z;
			const float s = lab.X - 0.0894841775f * lab.Y - 1.2914855480f * lab.Z;
			const float l3 = l * l * l;
			const float m3 = m * m * m;
			const float s3 = s * s * s;
			return Color3{
				std::clamp(4.0767416621f * l3 - 3.3077115913f * m3 + 0.2309699292f * s3, 0.0f, 1.0f),
				std::clamp(-1.2684380046f * l3 + 2.6097574011f * m3 - 0.3413193965f * s3, 0.0f, 1.0f),
				std::clamp(-0.0041960863f * l3 - 0.7034186147f * m3 + 1.7076147010f * s3, 0.0f, 1.0f)
			};
		}
	}

	Color3 EncodedColour(const Color3 &linear) {
		const auto encode = [](float channel) {
			channel = std::clamp(channel, 0.0f, 1.0f);
			return channel <= 0.0031308f ? channel * 12.92f
										 : 1.055f * std::pow(channel, 1.0f / 2.4f) - 0.055f;
		};
		return {encode(linear.R), encode(linear.G), encode(linear.B)};
	}

	Color3 DecodedColour(const Color3 &encoded) {
		const auto decode = [](float channel) {
			channel = std::clamp(channel, 0.0f, 1.0f);
			return channel <= 0.04045f ? channel / 12.92f : std::pow((channel + 0.055f) / 1.055f, 2.4f);
		};
		return {decode(encoded.R), decode(encoded.G), decode(encoded.B)};
	}

	Color3 MixPerceptual(const Color3 &from, const Color3 &to, float amount) {
		if (amount <= 0.0f) return from;
		if (amount >= 1.0f) return to;
		const Vector3 a = ToOklab(from);
		return FromOklab(a + (ToOklab(to) - a) * amount);
	}

	Color3 GroundColour(
		const GroundPalette &palette,
		const ClimateSample &climate,
		float light,
		const world::WorldPoint &place,
		uint64_t seed
	) {
		namespace noise = core::math::noise;
		// Two widths: drifts across a field, and mottling a few steps wide.
		const float drift = noise::Fractal(Combine(seed, 0x6472696674ull), place.X / 23.0, place.Z / 23.0, 3);
		const float mottle = noise::Fractal(Combine(seed, 0x6d6f74746cull), place.X / 4.5, place.Z / 4.5, 2);
		return GroundColour(palette, climate, light, drift * 0.2f + mottle * 0.12f);
	}

	Color3 GroundColour(const GroundPalette &palette, const ClimateSample &climate, float light, float vary) {
		const float parched = 1.0f - Ramp(0.18f, 0.62f, climate.Moisture + vary);
		const float hot = Ramp(20.0f, 34.0f, climate.Temperature + vary * 12.0f) *
						  Ramp(0.0f, 0.5f, 0.8f - climate.Moisture);
		const float poor = 0.35f * (1.0f - Ramp(0.1f, 0.5f, climate.Fertility + vary));
		const float dry = std::clamp(1.0f - (1.0f - parched) * (1.0f - hot) * (1.0f - poor), 0.0f, 1.0f);
		const float damp = Ramp(0.5f, 0.85f, climate.Moisture + vary) *
						   (0.35f + 0.65f * (1.0f - std::clamp(light, 0.0f, 1.0f)));
		const float cold = 1.0f - Ramp(-4.0f, 8.0f, climate.Temperature + vary * 10.0f);
		Color3 colour = MixPerceptual(palette.Lush, palette.Dry, dry);
		colour = MixPerceptual(colour, palette.Moss, damp);
		return MixPerceptual(colour, palette.Cold, cold * 0.85f);
	}
}
