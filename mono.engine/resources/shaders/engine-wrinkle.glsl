// engine/wrinkle: folds shaded from a Tension channel, for `Surface` and
// `MaterialLayer` code, and the profile `WrinkleMesh` seeds its folds with.
//
// A Tension output channel holds (compression, tension, cos 2phi, sin 2phi),
// phi the compression axis in the mesh's UV-aligned tangent space. The fold
// coordinate runs along that axis, wanders across it by low-frequency noise so
// crests bend and drift, and its height is the buckling amplitude
// `(lambda / pi) sqrt(2 c)` (at most 0.6 lambda) on a `((1 + cos) / 2)^gamma`
// profile, faded by a second noise so folds end at different places. Lengths
// are in any one unit: `at` and `wavelength` must agree.
//
// `scene::meshdeform::WrinkleHeight` is the CPU twin of this file, word for word.

#ifndef ENGINE_WRINKLE_GLSL
#define ENGINE_WRINKLE_GLSL

// Integer hash (Wellons' lowbias32).
uint WrinkleHash(uint x) {
	x ^= x >> 16u;
	x *= 0x7feb352du;
	x ^= x >> 15u;
	x *= 0x846ca68bu;
	x ^= x >> 16u;
	return x;
}

float WrinkleLattice(int index, float seed) {
	uint h = WrinkleHash(uint(index) ^ WrinkleHash(floatBitsToUint(seed)));
	return float(h & 0xFFFFFFu) / 16777215.0 * 2.0 - 1.0;
}

// Smooth value noise in -1..1 along one axis.
float WrinkleNoise(float x, float seed) {
	float cell = floor(x);
	float fraction = x - cell;
	float eased = fraction * fraction * (3.0 - 2.0 * fraction);
	int index = int(cell);
	return mix(WrinkleLattice(index, seed), WrinkleLattice(index + 1, seed), eased);
}

// Phase (radians) and amplitude of the fold field at `at`.
vec2 WrinkleProfile(vec2 at, vec2 axis, float compression, float wavelength, float seed) {
	if (!(wavelength > 0.0) || !(compression > 0.0)) return vec2(0.0);
	vec2 across = vec2(-axis.y, axis.x);
	float along = dot(at, axis);
	float side = dot(at, across);
	float wandered = along + 0.35 * wavelength * WrinkleNoise(side / (2.0 * wavelength), seed);
	float buckle = min(wavelength / 3.14159265 * sqrt(2.0 * compression), 0.6 * wavelength);
	float envelope = smoothstep(0.2, 0.6, WrinkleNoise(side / (3.0 * wavelength), seed + 17.0) * 0.5 + 0.5);
	return vec2(6.28318531 * wandered / wavelength, buckle * envelope);
}

// Fold height at `at` for a unit `axis`, a compression, a wavelength and a
// crest sharpness `gamma` (1 soft knits, 2.5 crisp fabrics).
float WrinkleHeight(vec2 at, vec2 axis, float compression, float wavelength, float sharpness, float seed) {
	vec2 profile = WrinkleProfile(at, axis, compression, wavelength, seed);
	if (profile.y <= 0.0) return 0.0;
	return profile.y * pow(0.5 * (1.0 + cos(profile.x)), max(sharpness, 0.01));
}

// d(height) / d(along the axis).
float WrinkleSlope(vec2 at, vec2 axis, float compression, float wavelength, float sharpness, float seed) {
	vec2 profile = WrinkleProfile(at, axis, compression, wavelength, seed);
	if (profile.y <= 0.0) return 0.0;
	float gamma = max(sharpness, 0.01);
	float crest = max(0.5 * (1.0 + cos(profile.x)), 1e-6);
	return profile.y * gamma * pow(crest, gamma - 1.0) * (-3.14159265 / wavelength) * sin(profile.x);
}

// The fold's tangent-space normal (x along the tangent, z out of the surface).
vec3 WrinkleNormal(vec2 at, vec2 axis, float compression, float wavelength, float sharpness, float seed) {
	float slope = WrinkleSlope(at, axis, compression, wavelength, sharpness, seed);
	return normalize(vec3(-slope * axis, 1.0));
}

// `lambda = 2 pi (B / K)^(1/4)`: a stiff film's wavelength on a soft base
// (Cerda and Mahadevan 2003).
float WrinkleWavelength(float fabricStiffness, float substrateStiffness) {
	if (!(fabricStiffness > 0.0) || !(substrateStiffness > 0.0)) return 0.0;
	return 6.28318531 * pow(fabricStiffness / substrateStiffness, 0.25);
}

// The unit compression axis of a Tension channel, in UV-aligned tangent space,
// or zero where the strain has no axis.
vec2 TensionAxis(vec4 tension) {
	if (tension.z == 0.0 && tension.w == 0.0) return vec2(0.0);
	float turn = 0.5 * atan(tension.w, tension.z);
	return vec2(cos(turn), sin(turn));
}

float TensionCompression(vec4 tension) {
	return tension.x;
}

float TensionStretch(vec4 tension) {
	return tension.y;
}

// The debug reading: blue where squashed, red where stretched, white at rest,
// each saturating at `full` (0.25 is a quarter squashed or stretched).
vec3 TensionDebugColour(vec4 tension, float full) {
	float squash = clamp(tension.x / max(full, 1e-4), 0.0, 1.0);
	float stretch = clamp(tension.y / max(full, 1e-4), 0.0, 1.0);
	vec3 colour = vec3(1.0);
	colour = mix(colour, vec3(0.05, 0.25, 1.0), squash);
	return mix(colour, vec3(1.0, 0.1, 0.05), stretch);
}

#endif
