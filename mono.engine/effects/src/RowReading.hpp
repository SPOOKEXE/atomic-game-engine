#pragma once

// How this module's rows are read: what no script could set reads as the default.

#include <engine/core/Bytes.hpp>
#include <engine/core/types/SequenceBytes.hpp>

#include <cstdint>
#include <limits>

namespace engine::effects {
	// The bound of a number a script may set to anything.
	inline constexpr float ANY_NUMBER = std::numeric_limits<float>::max();

	// Reads each number over a default, within its property's range when it has one.
	struct NumberReader {
		core::ByteReader &Bytes;

		void operator()(float &value, float low = -ANY_NUMBER, float high = ANY_NUMBER) const {
			value = Bytes.ReadFloatWithin(low, high, value);
		}
	};

	inline void ReadSequence(core::ByteReader &reader, core::NumberSequence &sequence) {
		core::ReadKeypoints(reader, sequence, 3 * sizeof(float), [&reader] {
			const auto number = [&reader] { return reader.ReadFloatWithin(-ANY_NUMBER, ANY_NUMBER, 0.0f); };
			const float time = number();
			const float value = number();
			return core::NumberKeypoint{time, value, number()};
		});
	}

	inline void ReadGradient(core::ByteReader &reader, core::ColorSequence &sequence) {
		core::ReadKeypoints(reader, sequence, 4 * sizeof(float), [&reader] {
			const auto number = [&reader] { return reader.ReadFloatWithin(-ANY_NUMBER, ANY_NUMBER, 0.0f); };
			const float time = number();
			const float red = number();
			const float green = number();
			return core::ColorKeypoint{time, core::Color3{red, green, number()}};
		});
	}

	// Reads an ordinal over a default, which one past `last` leaves as it was.
	template <class Enum> void ReadOrdinal(core::ByteReader &reader, Enum &value, Enum last) {
		const uint8_t ordinal = reader.ReadUInt8();
		if (ordinal <= static_cast<uint8_t>(last)) value = static_cast<Enum>(ordinal);
	}

	// Reads a colour over a default, which is what a channel that is not a number keeps.
	inline void ReadColour(core::ByteReader &reader, core::Color3 &colour) {
		for (float *channel : {&colour.R, &colour.G, &colour.B})
			*channel = reader.ReadFloatWithin(-ANY_NUMBER, ANY_NUMBER, *channel);
	}
}
