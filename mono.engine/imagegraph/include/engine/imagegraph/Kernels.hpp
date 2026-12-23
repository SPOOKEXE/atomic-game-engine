#pragma once

// Numbers an operation's per-pixel maths needs that are the same for every pixel. The CPU
// evaluator and a GPU host both take them from here, so the two agree.
//
// @tier L9 · shared

#include <engine/imagegraph/Document.hpp>

#include <array>
#include <vector>

namespace engine::imagegraph {
	// Where an image.project node's projector stands and how wide its camera sees.
	struct Projector {
		// Rows that turn an object-space vector into the projector's axes.
		std::array<std::array<double, 3>, 3> Rows{};
		// Tangent of half a camera's vertical field of view.
		double Reach = 1;
	};
	// Works out a projection node's projector.
	Projector ProjectorOf(const Project &node);

	// An image.curves node's points as input, output and slope. Slopes follow Fritsch and
	// Carlson's limiter, so each piece stays between its two outputs.
	std::vector<std::array<double, 3>> CurveKnots(const Curves &node);
}
