// How the map of the crowns lies in the world: `CrownFrame` of `foliage/CrownFrame.hpp`.
//
// Whoever draws the map and whoever reads it take a place in it from `CrownPlace`, so the crowns
// hang over the same ground for both.
#ifndef CROWN_FRAME_GLSL
#define CROWN_FRAME_GLSL

#include "engine-round.glsl"

struct CrownFrame {
	// xy the low corner of the map, z one over its side in metres and w the height its heights
	// count from, all along the frame. z is 0 when no crown shades a view.
	vec4 Window;
	// The middle of the map at the zero height of a round body, and the radius of that, or 0 in a
	// flat world.
	vec4 Origin;
	// The two ways across the map on a round body.
	vec4 Across, Along;
};

// A place along the frame: xz across the map in metres, and y its height. In a flat world it is
// the place itself.
//
// Round a body it is how high the place lies, and what stands under what lies under it here too.
vec3 CrownPlace(CrownFrame frame, vec3 world) {
	float radius = frame.Origin.w;
	if (radius <= 0.0) return world;
	vec3 from = world - frame.Origin.xyz, up = cross(frame.Along.xyz, frame.Across.xyz);
	// The far half of the body lies outside of every map.
	if (dot(from, up) <= -radius) return vec3(1e9, 0.0, 1e9);
	float height = AltitudeBeside(up, radius, 0.0, from), level = radius / (radius + height);
	return vec3(dot(from, frame.Across.xyz) * level, height, dot(from, frame.Along.xyz) * level);
}

#endif
