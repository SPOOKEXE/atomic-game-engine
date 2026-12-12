#pragma once

// Linear floating-point colour, normally 0..1 per channel.
//
// FromRGB takes the 0..255 sRGB bytes a person types and converts. Doing the
// conversion here rather than at the shader means one place knows the transfer
// function, and lighting maths never runs on sRGB values by accident.
//
// @tier L1 · shared

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

namespace engine::core {

	// An RGB colour stored in linear light for lighting and blending.
	//
	// Channels are normally in `[0, 1]`, but construction and arithmetic do not
	// clamp them.
	struct Color3 {
		// Linear red channel.
		float R = 0.0f;
		// Linear green channel.
		float G = 0.0f;
		// Linear blue channel.
		float B = 0.0f;

		// Constructs linear black.
		constexpr Color3() = default;
		// Constructs a colour from linear channels without conversion or clamping.
		//
		// @param r The linear red channel.
		// @param g The linear green channel.
		// @param b The linear blue channel.
		constexpr Color3(float r, float g, float b) : R(r), G(g), B(b) {}

		// Converts 8-bit sRGB channels to linear light with the standard piecewise curve.
		//
		// @param r The red sRGB channel in `[0, 255]`.
		// @param g The green sRGB channel in `[0, 255]`.
		// @param b The blue sRGB channel in `[0, 255]`.
		static Color3 FromRGB(uint8_t r, uint8_t g, uint8_t b) {
			return {ToLinear(r / 255.0f), ToLinear(g / 255.0f), ToLinear(b / 255.0f)};
		}

		// Constructs a colour from linear channels without conversion or clamping.
		//
		// @param r The linear red channel.
		// @param g The linear green channel.
		// @param b The linear blue channel.
		static constexpr Color3 FromLinear(float r, float g, float b) {
			return {r, g, b};
		}

		// Scales every linear channel without clamping.
		constexpr Color3 operator*(float scalar) const {
			return {R * scalar, G * scalar, B * scalar};
		}
		// Multiplies corresponding linear channels, as used for tinting.
		constexpr Color3 operator*(const Color3 &other) const {
			return {R * other.R, G * other.G, B * other.B};
		}
		// Adds corresponding linear channels without clamping.
		constexpr Color3 operator+(const Color3 &other) const {
			return {R + other.R, G + other.G, B + other.B};
		}

		// Reports whether all linear channels are exactly equal.
		constexpr bool operator==(const Color3 &other) const {
			return R == other.R && G == other.G && B == other.B;
		}

		// Interpolates linearly in linear-light RGB without clamping `alpha` or the result.
		//
		// `alpha` 0 returns this colour, 1 returns `target`, and values outside that
		// range extrapolate.
		constexpr Color3 Lerp(const Color3 &target, float alpha) const {
			return {
				R + (target.R - R) * alpha,
				G + (target.G - G) * alpha,
				B + (target.B - B) * alpha,
			};
		}

		// Builds a colour from hue, saturation and value, as Roblox's
		// `Color3.fromHSV` does: the result is stored as is, with no transfer
		// function. Hue wraps, so 1 is red again; saturation and value clamp to
		// `[0, 1]`.
		static Color3 FromHSV(float hue, float saturation, float value) {
			hue = hue - std::floor(hue);
			saturation = std::clamp(saturation, 0.0f, 1.0f);
			value = std::clamp(value, 0.0f, 1.0f);
			const float sector = hue * 6.0f;
			const int index = static_cast<int>(sector) % 6;
			const float fraction = sector - std::floor(sector);
			const float p = value * (1.0f - saturation);
			const float q = value * (1.0f - saturation * fraction);
			const float t = value * (1.0f - saturation * (1.0f - fraction));
			switch (index) {
			case 0:
				return {value, t, p};
			case 1:
				return {q, value, p};
			case 2:
				return {p, value, t};
			case 3:
				return {p, q, value};
			case 4:
				return {t, p, value};
			default:
				return {value, p, q};
			}
		}

		// The hue, saturation and value of the channels as stored, each clamped
		// to `[0, 1]` first. Hue is in `[0, 1)`, and 0 for a grey.
		void ToHSV(float &hue, float &saturation, float &value) const {
			const float r = std::clamp(R, 0.0f, 1.0f);
			const float g = std::clamp(G, 0.0f, 1.0f);
			const float b = std::clamp(B, 0.0f, 1.0f);
			const float high = std::max({r, g, b});
			const float low = std::min({r, g, b});
			const float range = high - low;
			value = high;
			saturation = high > 0.0f ? range / high : 0.0f;
			hue = 0.0f;
			if (range <= 0.0f) {
				return;
			}
			if (high == r) {
				hue = (g - b) / range;
			} else if (high == g) {
				hue = 2.0f + (b - r) / range;
			} else {
				hue = 4.0f + (r - g) / range;
			}
			hue /= 6.0f;
			if (hue < 0.0f) {
				hue += 1.0f;
			}
		}

		// Six lower-case hex digits, each channel clamped to `[0, 1]` and
		// rounded to a byte, with no transfer function and no `#`.
		std::string ToHex() const {
			static constexpr char DIGITS[] = "0123456789abcdef";
			std::string text;
			for (const float channel : {R, G, B}) {
				const auto byte = static_cast<uint8_t>(std::lround(std::clamp(channel, 0.0f, 1.0f) * 255.0f));
				text.push_back(DIGITS[byte >> 4]);
				text.push_back(DIGITS[byte & 15]);
			}
			return text;
		}

		// Reads `rrggbb` or the short `rgb`, with or without a leading `#`, in
		// either case. Each byte becomes `byte / 255` as stored.
		//
		// @return `false` for anything else, leaving `out` alone.
		static bool FromHex(std::string_view text, Color3 &out) {
			if (!text.empty() && text.front() == '#') {
				text.remove_prefix(1);
			}
			if (text.size() != 3 && text.size() != 6) {
				return false;
			}
			const auto digit = [](char c) -> int {
				if (c >= '0' && c <= '9') return c - '0';
				if (c >= 'a' && c <= 'f') return c - 'a' + 10;
				if (c >= 'A' && c <= 'F') return c - 'A' + 10;
				return -1;
			};
			float channels[3];
			const bool shortForm = text.size() == 3;
			for (size_t i = 0; i < 3; i++) {
				const int high = digit(text[shortForm ? i : i * 2]);
				const int low = digit(text[shortForm ? i : i * 2 + 1]);
				if (high < 0 || low < 0) {
					return false;
				}
				channels[i] = static_cast<float>(high * 16 + low) / 255.0f;
			}
			out = {channels[0], channels[1], channels[2]};
			return true;
		}

	  private:
		static float ToLinear(float channel) {
			if (channel <= 0.04045f) {
				return channel / 12.92f;
			}
			return std::pow((channel + 0.055f) / 1.055f, 2.4f);
		}
	};
}
