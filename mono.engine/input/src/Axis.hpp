#pragma once

// The one conversion of an SDL axis, so the controller rows and the device
// events can never disagree about what a stick reads.
//
// @tier L12 · client

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace engine::input {

	inline constexpr float AXIS_DEADZONE = 0.12f;

	inline float AxisValue(int16_t value, bool trigger = false) {
		const float normalized = trigger ? std::max(0.0f, static_cast<float>(value) / 32767.0f)
										 : std::max(-1.0f, static_cast<float>(value) / 32767.0f);
		if (trigger) {
			return normalized < AXIS_DEADZONE ? 0.0f : normalized;
		}
		const float magnitude = std::abs(normalized);
		return magnitude < AXIS_DEADZONE
				   ? 0.0f
				   : std::copysign((magnitude - AXIS_DEADZONE) / (1.0f - AXIS_DEADZONE), normalized);
	}
}
