// How the wind moves things that stand in it. The engine's plants and an authored
// `Vertex` share it, so both bend to the same gusts.

// How hard it blows at `at` on the ground, about 0.1 to 1. Gusts are waves that travel
// with the wind. `along` is its unit direction and `speed` is over 10 m/s. `gone` is by how
// many radians the gusts are further on than this speed since the clock's zero has them.
float WindGust(vec2 at, vec2 along, float speed, float seconds, float gone) {
	float ahead = dot(at, along), across = dot(at, vec2(-along.y, along.x));
	return 0.55 + 0.30 * sin(ahead * 0.055 - seconds * (0.5 + speed * 0.9) - gone + 0.9 * sin(across * 0.031)) +
		   0.15 * sin(ahead * 0.21 - seconds * 2.3 + across * 0.13);
}

// Seconds of shaking in a second of a wind of `speed` over 10 m/s: leaves flutter slowly in a
// light wind and no faster than this past 10 m/s. `ShakePace` in `FoliageDevice.hpp` is the same.
float WindShakePace(float speed) {
	return 0.35 + 0.65 * min(speed, 1.0);
}

// How far the wind moves the point `still` of a thing `height` metres tall.
//
// `wind` is its unit direction along the ground in x and z, `WindGust`'s `gone` in y, and its
// speed over 10 m/s. `lean` and `shake` are how far
// the point goes in a wind of 10 m/s, in metres. `phase` tells one thing from the next, in
// turns, `start` is where the point is in its shake, and `shaken` is `seconds` as `WindShakePace`
// has them go by.
vec3 WindSway(vec4 wind, vec2 at, vec3 still, float height, float lean, float shake, float phase, float start, float seconds, float shaken) {
	float speed = wind.w;
	vec2 along = wind.xz;
	float gust = WindGust(at, along, speed, seconds, wind.y);
	// A tall thing sways slowly.
	float beat = seconds * 3.4 / sqrt(max(height * 0.25, 0.3)) + phase * 6.2831853;
	lean *= speed;
	vec3 moved = vec3(along.x, 0.0, along.y) * (gust + 0.25 * sin(beat)) + vec3(-along.y, 0.0, along.x) * 0.18 * sin(beat * 0.73);
	vec3 bent = moved * lean;
	// A stem keeps its length, so what leans also drops.
	float side = length(moved.xz) * lean;
	bent.y -= side * side / (2.0 * height);
	shake *= min(speed, 2.0);
	vec3 rate = shaken * vec3(7.1, 9.3, 8.2) + dot(still, vec3(2.7, 3.1, 2.3)) + phase * 40.0 + start * 6.2831853;
	return bent + sin(rate) * shake * (0.4 + 0.6 * gust);
}
