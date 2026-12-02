#pragma once

#include <engine/core/types/Vector3.hpp>

#include <glm/glm.hpp>

#include <cmath>

namespace engine::render {
	// A pane is a slab, but its capture clips at one authored plane. Intersect
	// the viewing ray with that plane for both captured-image sampling and draw depth.
	//
	// Composed in double precision. The ray-plane term carries the eye and the
	// plane offset in world units, so in single precision a mouth a few hundred
	// studs from the origin lands its depth a sizeable fraction of a stud towards
	// the eye, and the pane then hides whatever stands just in front of it.
	inline glm::mat4 PortalImageSampling(
		const glm::mat4 &sampling,
		const core::Vector3 &eye,
		const core::Vector3 &centre,
		const core::Vector3 &normal
	) {
		const double distance = static_cast<double>(eye.X - centre.X) * normal.X +
								static_cast<double>(eye.Y - centre.Y) * normal.Y +
								static_cast<double>(eye.Z - centre.Z) * normal.Z;
		if (!std::isfinite(distance) || std::abs(distance) < 0.0001) return sampling;
		const glm::dvec4 origin{eye.X, eye.Y, eye.Z, 1};
		const glm::dvec4 plane{
			normal.X,
			normal.Y,
			normal.Z,
			-(static_cast<double>(normal.X) * centre.X + static_cast<double>(normal.Y) * centre.Y +
			  static_cast<double>(normal.Z) * centre.Z)
		};
		// Homogeneous ray-plane intersection preserves perspective interpolation
		// and the original positive clip-w on either side of the mouth.
		return glm::mat4(
			glm::dmat4(sampling) * (glm::dmat4{1} - glm::outerProduct(origin, plane) / distance)
		);
	}
}
