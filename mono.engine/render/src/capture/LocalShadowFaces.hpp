#pragma once

// The depth-map views a shadow-casting local light renders: six cube faces for
// a point light, one cone frustum for a spot. Shared by deferred lighting, the
// local-light capture and the fog pass so all three shadow the same way.

#include "RenderTypes.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace engine::render {
	// How many faces light `row` of `lights` renders.
	inline uint32_t LocalShadowFaceCount(const LightUniforms &lights, uint32_t row) {
		return lights.Direction[row].w <= -1.0f ? 6u : 1u;
	}

	// The view projection for one face of light `row`.
	//
	// @param nearPlane Where the map starts, past the light's own housing.
	inline glm::mat4
	LocalShadowFace(const LightUniforms &lights, uint32_t row, uint32_t face, float nearPlane) {
		static constexpr std::array<glm::vec3, 6> DIRECTIONS{{
			{1, 0, 0},
			{-1, 0, 0},
			{0, 1, 0},
			{0, -1, 0},
			{0, 0, 1},
			{0, 0, -1},
		}};
		static constexpr std::array<glm::vec3, 6> UPS{{
			{0, -1, 0},
			{0, -1, 0},
			{0, 0, 1},
			{0, 0, -1},
			{0, -1, 0},
			{0, -1, 0},
		}};
		const glm::vec3 position = glm::vec3(lights.Position[row]);
		const float range = lights.Position[row].w;
		const float near = std::clamp(nearPlane, 0.05f, std::max(range * 0.5f, 0.05f));
		if (lights.Direction[row].w <= -1.0f) {
			return glm::perspectiveRH_ZO(glm::radians(90.0f), 1.0f, near, range) *
				   glm::lookAtRH(position, position + DIRECTIONS[face % 6], UPS[face % 6]);
		}
		const float angle = 2.0f * std::acos(std::clamp(lights.Direction[row].w, -0.999f, 0.999f));
		const glm::vec3 direction = glm::normalize(glm::vec3(lights.Direction[row]));
		const glm::vec3 up = std::abs(direction.y) > 0.99f ? glm::vec3{0, 0, 1} : glm::vec3{0, 1, 0};
		return glm::perspectiveRH_ZO(angle, 1.0f, near, range) *
			   glm::lookAtRH(position, position + direction, up);
	}
}
