#include "foliage/CrownFrame.hpp"

#include <glm/common.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>

namespace engine::render {
	CrownStand
	CrownStandOf(const scene::PlanetSet::Body *body, const core::Vector3 &eye, const CrownStand &last) {
		CrownStand stand;
		if (body == nullptr) {
			stand.Corner = glm::round(glm::vec2(eye.X, eye.Z) / CROWN_STEP) * CROWN_STEP - CROWN_SPAN * 0.5f;
			return stand;
		}
		stand.Body = {body->Middle[0], body->Middle[1], body->Middle[2], double(body->Planet.Radius)};
		const double radius = stand.Body.w;
		const glm::dvec3 from = glm::dvec3(eye.X, eye.Y, eye.Z) - glm::dvec3(stand.Body);
		const double away = glm::length(from);
		const glm::dvec3 up = away > 0.0 ? from / away : glm::dvec3(0.0, 1.0, 0.0);
		// Metres over the ground from the middle of the last map, along its sides.
		const glm::dvec3 along = glm::cross(last.Across, last.Up);
		const glm::dvec2 gone = glm::dvec2(glm::dot(up, last.Across), glm::dot(up, along)) * radius;
		if (glm::dot(up, last.Up) > 0.0 && std::max(std::abs(gone.x), std::abs(gone.y)) < CROWN_SPAN) {
			stand.Up = last.Up, stand.Across = last.Across;
			if (std::max(std::abs(gone.x), std::abs(gone.y)) < CROWN_STEP) return stand;
			const glm::dvec2 steps = glm::round(gone / double(CROWN_STEP)) * double(CROWN_STEP) / radius;
			const double left = 1.0 - glm::dot(steps, steps);
			if (left > 0.5) {
				stand.Up =
					glm::normalize(last.Up * std::sqrt(left) + last.Across * steps.x + along * steps.y);
				stand.Across = glm::normalize(last.Across - stand.Up * glm::dot(last.Across, stand.Up));
				return stand;
			}
		}
		// A place of its own. Where up is +Y the sides are those of a flat world.
		const glm::dvec3 side = std::abs(up.x) < 0.9 ? glm::dvec3(1.0, 0.0, 0.0) : glm::dvec3(0.0, 0.0, 1.0);
		stand.Up = up;
		stand.Across = glm::normalize(side - up * glm::dot(side, up));
		return stand;
	}

	CrownFrame CrownFrameOf(const CrownStand &stand, const core::Vector3 &eye) {
		CrownFrame frame;
		const double radius = stand.Body.w;
		if (radius <= 0.0) {
			frame.Window = {stand.Corner, 1.0f / CROWN_SPAN, eye.Y};
			return frame;
		}
		const glm::dvec3 middle(stand.Body);
		const double height = glm::length(glm::dvec3(eye.X, eye.Y, eye.Z) - middle) - radius;
		frame.Window = {-CROWN_SPAN * 0.5f, -CROWN_SPAN * 0.5f, 1.0f / CROWN_SPAN, float(height)};
		frame.Origin = {glm::vec3(middle + stand.Up * radius), float(radius)};
		frame.Across = {glm::vec3(stand.Across), 0.0f};
		frame.Along = {glm::vec3(glm::cross(stand.Across, stand.Up)), 0.0f};
		return frame;
	}

	glm::vec3 CrownPlace(const CrownFrame &frame, const glm::vec3 &world) {
		const float radius = frame.Origin.w;
		if (radius <= 0.0f) return world;
		const glm::dvec3 from = glm::dvec3(world) - glm::dvec3(frame.Origin);
		const glm::dvec3 across(frame.Across), along(frame.Along);
		const double out = glm::length(from + glm::cross(along, across) * double(radius));
		if (out <= 0.0) return {0.0f, -radius, 0.0f};
		const double level = radius / out;
		return {glm::dot(from, across) * level, out - radius, glm::dot(from, along) * level};
	}
}
