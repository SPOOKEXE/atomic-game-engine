// Which way is up at a place, and how high it lies.
//
// A flat world has +Y up. In one with round bodies (`scene/planets/Planets.hpp`) up is the way
// out of the body nearest to the eye. `PlaceRows` in `render/src/sky/AirModel.hpp` fills the rows
// once for each view, so mirrors and doorways have their own.
//
// Include after `portal-shadow-beams.glsl`, whose block holds the rows, or after defining
// AIR_HEAD(row) for a pass that has them elsewhere. A place is in the metres of the view.
#ifndef ENGINE_PLACE_GLSL
#define ENGINE_PLACE_GLSL

#include "engine-round.glsl"

#ifndef AIR_HEAD
#define AIR_HEAD(row) ((row) < 6 ? beams.Plane[(row) % 6] : beams.Region[(row) % 6])
#endif

// xyz the way up at the eye, w metres from the middle of the body to its zero height, or zero in
// a flat world.
#define PLACE_BODY AIR_HEAD(0)
// xyz the eye, w how high it lies.
#define PLACE_EYE AIR_HEAD(1)

bool PlaceIsRound() {
	return PLACE_BODY.w > 0.0;
}

vec3 PlaceUp(vec3 world) {
	if (PLACE_BODY.w <= 0.0) return vec3(0.0, 1.0, 0.0);
	return UpBeside(PLACE_BODY.xyz, PLACE_BODY.w + PLACE_EYE.w, world - PLACE_EYE.xyz);
}

// Metres over the zero height of the body, or over the world's zero in a flat world.
float PlaceAltitude(vec3 world) {
	if (PLACE_BODY.w <= 0.0) return world.y;
	return AltitudeBeside(PLACE_BODY.xyz, PLACE_BODY.w, PLACE_EYE.w, world - PLACE_EYE.xyz);
}

// How far something that looks along `way` looks up, -1 to 1.
float PlaceFacing(vec3 way, vec3 world) {
	return PLACE_BODY.w <= 0.0 ? way.y : dot(way, PlaceUp(world));
}

// How much of the light from straight above falls on a surface.
float FacesUp(vec3 normal, vec3 world) {
	return max(PlaceFacing(normal, world), 0.0);
}

#endif
