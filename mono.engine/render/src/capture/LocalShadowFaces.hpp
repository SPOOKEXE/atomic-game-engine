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
	// @param nearPlane Where the map starts, in metres.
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

	// A box of the picture, from 0 to 1 with nought at the top left.
	struct PictureBox {
		glm::vec2 Low{0.0f};
		glm::vec2 High{1.0f};
		// Nothing is in it when this is `false`.
		bool Any = true;
	};

	// Where in the picture face `face` of light `row` can light anything, or somewhat more.
	inline PictureBox LocalShadowFaceBox(
		const LightUniforms &lights, uint32_t row, uint32_t face, const glm::mat4 &viewProjection
	) {
		const glm::dvec3 position = glm::dvec3(lights.Position[row]);
		const double range = lights.Position[row].w;
		std::array<glm::dvec3, 8> points;
		points.fill(position);
		if (lights.Direction[row].w <= -1.0f) {
			// A face of the cube around the light, and the light itself.
			const int axis = static_cast<int>(face % 6) / 2;
			for (int corner = 0; corner < 4; ++corner) {
				points[corner][axis] += face % 2 == 0 ? range : -range;
				points[corner][(axis + 1) % 3] += corner % 2 == 0 ? range : -range;
				points[corner][(axis + 2) % 3] += corner < 2 ? range : -range;
			}
		} else {
			for (int corner = 0; corner < 8; ++corner)
				for (int axis = 0; axis < 3; ++axis)
					points[corner][axis] += (corner >> axis) % 2 == 0 ? range : -range;
		}

		PictureBox box{glm::vec2{1.0f}, glm::vec2{0.0f}, false};
		std::array<int, 5> beyond{};
		const glm::dmat4 matrix(viewProjection);
		bool behind = false;
		for (const glm::dvec3 &point : points) {
			const glm::dvec4 seen = matrix * glm::dvec4(point, 1.0);
			beyond[0] += seen.x < -seen.w;
			beyond[1] += seen.x > seen.w;
			beyond[2] += seen.y < -seen.w;
			beyond[3] += seen.y > seen.w;
			beyond[4] += seen.w <= 0.0;
			behind = behind || !(seen.w > 1e-4);
			if (behind) continue;
			const glm::vec2 at{0.5 + 0.5 * seen.x / seen.w, 0.5 - 0.5 * seen.y / seen.w};
			box.Low = glm::min(box.Low, at);
			box.High = glm::max(box.High, at);
		}
		if (std::ranges::count(beyond, static_cast<int>(points.size())) != 0) return box;
		// What goes past the eye has no edges in the picture.
		if (behind) return {};
		box.Low = glm::max(box.Low, glm::vec2{0.0f});
		box.High = glm::min(box.High, glm::vec2{1.0f});
		box.Any = true;
		return box;
	}
}
