#pragma once

// How the map of the crowns lies in the world.
//
// In a flat world it lies along X and Z. Round a body it lies level where the eye is, and stays where
// it is until the eye has gone on by a step. Then it goes along by whole steps over the ground without
// turning, so that its texels fall on the same places as before and nothing in the picture jumps.

#include <engine/core/types/Vector3.hpp>
#include <engine/scene/planets/Planets.hpp>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <cstdint>

namespace engine::render {
	// Texels a side of the map of crowns, and metres a texel.
	inline constexpr uint32_t CROWN_SIDE = 512;
	inline constexpr float CROWN_TEXEL = 1.0f;
	// Metres a side.
	inline constexpr float CROWN_SPAN = float(CROWN_SIDE) * CROWN_TEXEL;
	// The metres it goes along by at once, a whole number of texels on every level that is read near
	// the eye.
	inline constexpr float CROWN_STEP = CROWN_SPAN / 16.0f;

	// Where a map lies, without the height of the eye. Two that are equal hold the same ground.
	struct CrownStand {
		// The way up at the middle of the map and one way across it, both of length one. Up is zero in
		// a flat world.
		glm::dvec3 Up{0.0}, Across{1.0, 0.0, 0.0};
		// The middle of the body and its radius.
		glm::dvec4 Body{0.0};
		// The low corner in a flat world, on X and Z.
		glm::vec2 Corner{0.0f};

		bool operator==(const CrownStand &) const = default;
	};

	// The row that `crown-frame.glsl` reads.
	struct CrownFrame {
		// xy the low corner, z one over the side in metres, and w the height that heights count from. A
		// z of zero is a view no crown shades.
		glm::vec4 Window{0.0f};
		// The middle of the map at the zero height of a round body, and the radius of that, or zero in
		// a flat world.
		glm::vec4 Origin{0.0f};
		// The two ways across the map on a round body.
		glm::vec4 Across{0.0f}, Along{0.0f};
	};

	// Where the map of a view lies now.
	//
	// @param body Whose ground the eye is over, or null in a flat world.
	// @param last Where the map that is drawn lies.
	CrownStand
	CrownStandOf(const scene::PlanetSet::Body *body, const core::Vector3 &eye, const CrownStand &last);

	// The row of a map that is drawn now.
	CrownFrame CrownFrameOf(const CrownStand &stand, const core::Vector3 &eye);

	// `CrownPlace` of `crown-frame.glsl`, but for the far half of a body.
	glm::vec3 CrownPlace(const CrownFrame &frame, const glm::vec3 &world);
}
