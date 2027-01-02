// Up and height beside a point of a round body, for whoever knows both at that point.
//
// `engine-place.glsl` is for a pass that has the rows of its view.
#ifndef ENGINE_ROUND_GLSL
#define ENGINE_ROUND_GLSL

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

// Metres along `way` to a ball of `radius`, from `altitude` over it where up is `up`, or below zero
// for a way that misses it.
float BallAlong(vec3 up, float radius, float altitude, vec3 way) {
	float out_ = radius + altitude, level = dot(up, way), ahead = out_ * level;
	if (level >= 0.0) return -1.0;
	// Metres squared the start lies outside, and what is left of the ball beside the way. Each is
	// worked out in the way that keeps its digits, near the ball and far from it.
	vec3 side = cross(up, way);
	float over = altitude * (2.0 * radius + altitude);
	float into = altitude < radius ? ahead * ahead - over : radius * radius - out_ * out_ * dot(side, side);
	return into > 0.0 ? over / (-ahead + sqrt(into)) : -1.0;
}

// A way as it would be where up is +Y, turned by the shortest turn between the two.
vec3 AsSeenLevel(vec3 way, vec3 up) {
	// Straight down there is no shortest one, and this is a half turn.
	if (up.y < -0.999999) return vec3(way.x, -way.yz);
	vec3 axis = vec3(-up.z, 0.0, up.x);
	return way * up.y + cross(axis, way) + axis * (dot(axis, way) / (1.0 + up.y));
}

// The other way round: a way that belongs to level ground, on ground where up is `up`.
vec3 FromLevel(vec3 way, vec3 up) {
	if (up.y < -0.999999) return vec3(way.x, -way.yz);
	vec3 axis = vec3(-up.z, 0.0, up.x);
	return way * up.y - cross(axis, way) + axis * (dot(axis, way) / (1.0 + up.y));
}

#endif
