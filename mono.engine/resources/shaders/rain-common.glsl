// Rain arithmetic shared by authored surfaces (`engine/rain`), the wetness
// update and the precipitation particles. Pure functions over explicit inputs;
// nothing here names a binding.

#ifndef RAIN_COMMON
#define RAIN_COMMON

const float RAIN_PI = 3.14159265;

// A world position in the rain map: xy 0..1 with v down, as a shadow map is
// read, and z the depth along the fall, 0..1. The rows are the affine ortho
// transform `RainExposureMap` builds.
vec3 RainMapCoordinate(vec4 rowX, vec4 rowY, vec4 rowZ, vec3 position) {
	vec4 point = vec4(position, 1.0);
	vec3 clip = vec3(dot(rowX, point), dot(rowY, point), dot(rowZ, point));
	return vec3(clip.x * 0.5 + 0.5, 0.5 - clip.y * 0.5, clip.z);
}

// The share of nine map taps a texel apart that see open sky above `coordinate`;
// 1 outside the map, which covers only the box round the camera. `bias` is in
// depth units.
float RainMapOpen(sampler2D map, vec3 coordinate, float texel, float bias) {
	if (coordinate.x < 0.0 || coordinate.y < 0.0 || coordinate.x > 1.0 || coordinate.y > 1.0 ||
		coordinate.z < 0.0 || coordinate.z > 1.0)
		return 1.0;
	float open = 0.0;
	for (int y = -1; y <= 1; y++) {
		for (int x = -1; x <= 1; x++) {
			float roof = textureLod(map, coordinate.xy + vec2(x, y) * texel, 0.0).r;
			open += coordinate.z - bias <= roof ? 1.0 : 0.0;
		}
	}
	return open / 9.0;
}

// How squarely a face meets rain falling along `direction`: Lagarde's
// `max(0, -n.d)^0.5`, so a wall in still air stays dry and a slope wets less.
float RainFacing(vec3 normal, vec3 direction) {
	return sqrt(max(0.0, -dot(normal, direction)));
}

uvec4 RainPcg4(uvec4 v) {
	v = v * 1664525u + 1013904223u;
	v.x += v.y * v.w;
	v.y += v.z * v.x;
	v.z += v.x * v.y;
	v.w += v.y * v.z;
	v ^= v >> 16u;
	v.x += v.y * v.w;
	v.y += v.z * v.x;
	v.z += v.x * v.y;
	v.w += v.y * v.z;
	return v;
}

// Four uniform values in 0..1 for an integer cell and a salt.
vec4 RainHash(vec2 cell, uint salt) {
	return vec4(RainPcg4(uvec4(uvec2(ivec2(cell)), salt, 0x9E3779B9u))) * (1.0 / 4294967296.0);
}

// One of Lagarde's ripple layers at a position in metres: a ring per cell of
// `RAIN_RIPPLE_CELL_METRES`, the procedural form of his ripple texture
// (R the ring's falloff from its centre, GB its direction, A its time offset).
// Returns the tangent-space slope, scaled down when the layer is weak.
const float RAIN_RIPPLE_CELL_METRES = 0.14;
vec2 RainRippleLayer(vec2 position, float time, float weight) {
	vec2 p = position / RAIN_RIPPLE_CELL_METRES;
	vec2 cell = floor(p);
	vec4 seed = RainHash(cell, 0x52495050u);
	vec2 jitter = (seed.xy - 0.5) * 0.2;
	// The ring stays inside its cell, so one cell answers.
	float reach = 0.48 - max(abs(jitter.x), abs(jitter.y));
	vec2 offset = p - cell - 0.5 - jitter;
	float distance = length(offset);
	float ring = clamp(1.0 - distance / reach, 0.0, 1.0);
	vec2 direction = offset / max(distance, 1e-4);
	float dropFraction = fract(seed.w + time);
	float timeFraction = dropFraction - 1.0 + ring;
	float dropFactor = clamp(0.2 + weight * 0.8 - dropFraction, 0.0, 1.0);
	float height = dropFactor * ring * sin(clamp(timeFraction * 9.0, 0.0, 3.0) * RAIN_PI);
	return direction * height * 0.35;
}

// Weights of the four ripple layers at a rate (1 = 10 mm/h): each switches on
// over one quarter of the intensity. `scene::RippleWeights` is the CPU twin.
vec4 RainRippleWeights(float rate) {
	return clamp((vec4(rate) - vec4(0.0, 0.25, 0.5, 0.75)) * 4.0, 0.0, 1.0);
}

// Lagarde's four ripple layers over a level surface, as a tangent-space normal
// with z up the surface.
vec3 RainRipples(vec2 position, float rate, float time) {
	vec4 weights = RainRippleWeights(rate);
	vec2 slope = vec2(0.0);
	slope += weights.x * RainRippleLayer(position + vec2(0.25, 0.0), time * 1.0 + 0.0, weights.x);
	slope += weights.y * RainRippleLayer(position + vec2(-0.55, 0.3), time * 0.85 + 0.2, weights.y);
	slope += weights.z * RainRippleLayer(position + vec2(0.6, 0.85), time * 0.93 + 0.45, weights.z);
	slope += weights.w * RainRippleLayer(position + vec2(0.5, -0.75), time * 1.13 + 0.7, weights.w);
	return normalize(vec3(slope, 1.0));
}

#endif
