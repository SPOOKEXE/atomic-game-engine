// Half floats that a small step still moves.
//
// They cannot hold a step smaller than half their spacing, and what dries over minutes
// moves less than that each frame. A value is rounded up or down at random, in proportion to
// where it falls, so what is kept follows its equation on average instead of sticking.

#ifndef HALF_ROUND_GLSL
#define HALF_ROUND_GLSL

uint HalfRoundMix(uint value) {
	value ^= value >> 16u;
	value *= 0x7feb352du;
	value ^= value >> 15u;
	value *= 0x846ca68bu;
	value ^= value >> 16u;
	return value;
}

// `value` rounded to a neighbouring half float, up with the probability of its
// distance from the lower one.
float RoundHalf(float value, uint seed) {
	float magnitude = abs(value);
	if (magnitude < 6.1035e-5) return 0.0;
	float spacing = exp2(floor(log2(magnitude)) - 10.0);
	float random = float(HalfRoundMix(seed) >> 8u) * (1.0 / 16777216.0);
	return sign(value) * floor(magnitude / spacing + random) * spacing;
}

#endif
