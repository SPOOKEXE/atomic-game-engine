#pragma once

// A `GpuBodyField`'s shapes as the body shaders read them.
//
// A hull is moved so its centre of mass is the origin and its principal axes are
// the axes, which leaves three numbers of inertia and lets one struct serve
// every kind. A box is a hull with eight corners.
//
// @tier L12 · client

#include <engine/scene/environment/GpuBodyField.hpp>

#include <glm/vec4.hpp>

#include <array>
#include <cstdint>

namespace engine::render {
	// What Euler's formula allows a convex solid of that many corners.
	inline constexpr size_t BODY_HULL_POINTS = scene::MAX_GPU_BODY_HULL_POINTS;
	inline constexpr size_t BODY_HULL_FACES = 2 * BODY_HULL_POINTS - 4;
	inline constexpr size_t BODY_HULL_EDGES = 3 * BODY_HULL_POINTS - 6;

	// One shape at full size and a density of its own, as `body-shapes.glsl` lays
	// it out. A body of scale `s` weighs `s` cubed times the mass, and has its
	// inertia per kilogram times `s` squared.
	struct BodyShapeRow {
		uint32_t Kind = 0;
		uint32_t PointCount = 0;
		uint32_t FaceCount = 0;
		uint32_t EdgeCount = 0;
		// A round shape's radius and half its core segment along Y. W is the
		// radius of a ball about the centre of mass that holds the shape.
		glm::vec4 Size{0.0f};
		// Principal inertia per kilogram, and the mass.
		glm::vec4 Inertia{0.0f};
		// Layer, event mask, event bits and the impulse threshold's bits.
		std::array<uint32_t, 4> Report{};
		// Colour, and the smallest scale a body is made at.
		glm::vec4 Look{0.0f};
		// Turns the body's axes to the authored ones, and the centre of mass in
		// the authored space.
		//@{
		glm::vec4 Turn{0.0f, 0.0f, 0.0f, 1.0f};
		glm::vec4 Centre{0.0f};
		//@}
		std::array<glm::vec4, BODY_HULL_POINTS> Points{};
		// Outward normal and offset.
		std::array<glm::vec4, BODY_HULL_FACES> Planes{};
		// Each face's first corner in `Loops`, and its corner count from bit 16.
		std::array<uint32_t, BODY_HULL_FACES> Faces{};
		// Two corners and the two faces they divide, a byte each. The run from the
		// first corner to the second goes round the first face.
		std::array<uint32_t, BODY_HULL_EDGES + 2> Edges{};
		// Corner indices round each face, seen from outside, a byte each.
		std::array<uint32_t, (2 * BODY_HULL_EDGES + 3) / 4 + 3> Loops{};
	};
	static_assert(sizeof(BodyShapeRow) == 16 * 112, "matches BODY_SHAPE_WORDS in body-shapes.glsl");

	// The row of one valid shape. A hull too thin or tangled to close becomes the
	// box round its points, and an unset slot a row of kind zero.
	BodyShapeRow BodyShapeRowOf(const scene::GpuBodyShape &shape);
}
