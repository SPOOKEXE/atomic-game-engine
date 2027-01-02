// How the denoiser keeps what it found from pass to pass and frame to frame (R08).
//
// Light is rgb and the variance of its brightness. Its moments are the brightness,
// its square, the frames in them, and how far the light came. Both are half floats;
// with RAY_SHADOW defined they are bytes, since none of a shadow's light is over one
// and few of its steps can be told apart.

// Four numbers from zero up to one, by chance.
vec4 Chances(uvec4 bits, uvec2 seed) {
	uint mixed = (seed.x * 1664525u + seed.y) * 1013904223u ^ bits.x ^ (bits.y << 7) ^ (bits.z >> 5);
	mixed = (mixed ^ (mixed >> 16)) * 0x7feb352du;
	mixed = (mixed ^ (mixed >> 15)) * 0x846ca68bu;
	mixed ^= mixed >> 16;
	return vec4((uvec4(mixed) >> uvec4(0u, 8u, 16u, 24u)) & 255u) / 256.0;
}

// `value`, none of it below zero, as numbers the image holds exactly: the one below or
// the one above, by chance, so that it is right on average. A store may round down,
// and an average that is stored again every frame would darken by it.
//@{
#ifdef RAY_SHADOW
#define RAY_SIGNAL_FORMAT rgba8
vec4 Fair(vec4 value, uvec2 seed) {
	return floor(clamp(value, 0.0, 1.0) * 255.0 + Chances(floatBitsToUint(value), seed)) / 255.0;
}
#else
#define RAY_SIGNAL_FORMAT rgba16f
vec4 Fair(vec4 value, uvec2 seed) {
	uvec4 bits = floatBitsToUint(value);
	// The step between neighbouring half floats of this size.
	uvec4 power = max((bits >> 23) & 255u, uvec4(113u)) - 10u;
	vec4 step = uintBitsToFloat(power << 23);
	return min(floor(value / step + Chances(bits, seed)) * step, vec4(65504.0));
}
#endif
//@}

vec4 PackLight(vec4 light, uvec2 seed) {
#ifdef RAY_SHADOW
	// What is at most one varies by a quarter at most.
	light.a = 2.0 * sqrt(light.a);
#endif
	return Fair(light, seed);
}
vec4 UnpackLight(vec4 light) {
#ifdef RAY_SHADOW
	light.a *= 0.25 * light.a;
#endif
	return light;
}

vec4 PackMoments(vec4 moments, uvec2 seed) {
#ifdef RAY_SHADOW
	moments.z /= 255.0;
	// By size, from a few millimetres to tens of kilometres. Zero is not known.
	if (moments.w > 0.0) moments.w = clamp((log2(moments.w) + 8.0) / 24.0, 1.0 / 255.0, 1.0);
#endif
	return Fair(moments, seed);
}
vec4 UnpackMoments(vec4 moments) {
#ifdef RAY_SHADOW
	moments.z *= 255.0;
	if (moments.w > 0.0) moments.w = exp2(moments.w * 24.0 - 8.0);
#endif
	return moments;
}
