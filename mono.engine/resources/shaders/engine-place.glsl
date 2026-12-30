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

#ifndef AIR_HEAD
#define AIR_HEAD(row) ((row) < 6 ? beams.Plane[(row)] : beams.Region[(row) - 6])
#endif

// xyz the way up at the eye, w metres from the middle of the body to its zero height, or zero in
// a flat world.
#define PLACE_BODY AIR_HEAD(0)
// xyz the eye, w how high it lies.
#define PLACE_EYE AIR_HEAD(1)

bool PlaceIsRound() {
	return PLACE_BODY.w > 0.0;
}

// The way up `from` metres off a point with its own `up`, `radius` from the middle.
vec3 UpBeside(vec3 up, float radius, vec3 from) {
	return normalize(up + from / radius);
}

// How high a place lies that is `from` metres off one at `altitude`. Length less radius would
// be off by half a metre on a body like the Earth, so the radius never enters alone.
float AltitudeBeside(vec3 up, float radius, float altitude, vec3 from) {
	float out_ = radius + altitude, more = 2.0 * out_ * dot(from, up) + dot(from, from);
	return altitude + more / (sqrt(max(out_ * out_ + more, 0.0)) + out_);
}

vec3 PlaceUp(vec3 world) {
	if (PLACE_BODY.w <= 0.0) return vec3(0.0, 1.0, 0.0);
	return UpBeside(PLACE_BODY.xyz, PLACE_BODY.w + PLACE_EYE.w, world - PLACE_EYE.xyz);
}

// Metres over the zero height of the body, or over the world's zero in a flat world.
float PlaceAltitude(vec3 world) {
	if (PLACE_BODY.w <= 0.0) return PLACE_EYE.w + (world.y - PLACE_EYE.y);
	return AltitudeBeside(PLACE_BODY.xyz, PLACE_BODY.w, PLACE_EYE.w, world - PLACE_EYE.xyz);
}

// A way as it would be where up is +Y, turned by the shortest turn between the two.
vec3 AsSeenLevel(vec3 way, vec3 up) {
	// Straight down there is no shortest one, and this is a half turn.
	if (up.y < -0.999999) return vec3(way.x, -way.yz);
	vec3 axis = vec3(-up.z, 0.0, up.x);
	return way * up.y + cross(axis, way) + axis * (dot(axis, way) / (1.0 + up.y));
}

// How far something that looks along `way` looks up, -1 to 1.
float PlaceFacing(vec3 way, vec3 world) {
	return PLACE_BODY.w <= 0.0 ? way.y : dot(way, PlaceUp(world));
}

#endif
