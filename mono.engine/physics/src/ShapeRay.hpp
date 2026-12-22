#pragma once

// A ray against one exact collider shape. Private to this module.
//
// The conventions are `core/math/Raycast.hpp`'s: the distance is the entry, zero
// from inside, the normal points out of the surface entered through, and only an
// entry within `maxDistance` counts. Boxes and spheres are that header's own
// tests; a cylinder, a capsule, a hull and a mesh in their own frames are here.

#include "ShapeSupport.hpp"

#include <engine/core/math/Raycast.hpp>
#include <engine/core/types/Ray.hpp>

namespace engine::physics {

	// What a ray did to one shape, the normal in world space.
	using ShapeHit = core::math::raycast::Hit;

	// Intersects a ray with a placed collider, keeping the entry.
	//
	// @param shape       The collider and where it is.
	// @param ray         Origin and unit direction.
	// @param maxDistance How far the caller is travelling, in metres.
	// @return The entry, or a miss.
	ShapeHit IntersectRayShape(const ShapeInstance &shape, const core::Ray &ray, float maxDistance);
}
