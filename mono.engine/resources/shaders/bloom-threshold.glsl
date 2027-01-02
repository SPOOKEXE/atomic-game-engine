// What a pixel gives to the bloom.
//
// Written in the subset of GLSL that is also C++ over GLM, because
// `render/tests/BloomGpu.cpp` compiles this file and checks it.

// The part of a colour's light that is over the threshold, in the colour it has. The
// strongest channel says how much that is and the others follow it: a threshold taken
// from each channel by itself leaves of a pale green only its green.
vec3 LightOver(vec3 colour, float threshold) {
	float most = max(colour.r, max(colour.g, colour.b));
	return colour * (max(most - threshold, 0.0f) / max(most, 0.0001f));
}
