#pragma once

#include <glm/vec2.hpp>

namespace engine::render {

	// The fog of a view, as `FogShare` in fog.glsl reads it from the first half of every
	// pass's fog.
	//
	// @param start Metres from the eye at which the fog begins.
	// @param end Metres at which it is complete. Never below zero.
	// @param hazeDistance Above zero, the metres of haze that take the place of `end`. It
	//                     travels as a number below zero, which no end is, so no pass needs
	//                     another field.
	// @param back Metres from the eye to the glass or lens it stands behind.
	inline glm::vec2 FogRangeOf(float start, float end, float hazeDistance, float back) {
		return {start + back, hazeDistance > 0.0f ? -hazeDistance : end + back};
	}
}
