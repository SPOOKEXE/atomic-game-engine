// A surface of water that is not level: the sides and the bottom of a box of it. Every pass
// that draws one takes these from here.
//
// Before this, include water-shape.glsl and water-micro-normal.glsl and declare the uniform
// blocks `view` and `body`.

#ifndef WATER_FACE_GLSL
#define WATER_FACE_GLSL

// How far a surface that faces along `normal` counts as such, 0 for a level one.
float WaterSideways(vec3 normal) {
	return WaterEnclosed(body.Row) ? 1.0 - smoothstep(0.5, 0.85, normal.y) : 0.0;
}

// The normal of a face with small ripples that wander over it. There is no wind on it and no
// current along it, so they are the same on every side.
//
// @param spread As `WaterMicroNormal` gives it.
vec3 WaterFaceNormal(vec3 world, vec3 face, float footprint, out float spread) {
	const vec2 BREEZE = vec2(1.7, 1.1);
	vec3 along = abs(face.y) > 0.99 ? vec3(1.0, 0.0, 0.0) : normalize(cross(vec3(0.0, 1.0, 0.0), face));
	vec3 down = cross(face, along);
	vec3 rippled = WaterMicroNormal(vec3(dot(world, along), 0.0, dot(world, down)), vec3(0.0, 1.0, 0.0), vec2(0.0),
		vec3(0.0), BREEZE, 0.0, view.Row.Eye.w, footprint, 0.6 * body.Row.Look.z, spread);
	return along * rippled.x + face * rippled.y + down * rippled.z;
}

// The place that shows through a face, for an eye outside the water: light is bent as it goes in and
// goes on as it came once it is out on the other side.
//
// @param within Metres of water along the straight line.
// @param all Metres along it to what is behind.
vec3 WaterSeenThrough(vec3 world, vec3 eye, vec3 normal, float within, float all) {
	vec3 bent = refract(-eye, dot(normal, eye) < 0.0 ? -normal : normal, 1.0 / 1.333);
	return world + bent * within - eye * max(all - within, 0.0);
}

#endif
