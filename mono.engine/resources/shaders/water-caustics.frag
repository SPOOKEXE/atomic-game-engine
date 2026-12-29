#version 450

// How much light lands here: as many times what a flat surface lets through as the patch of
// light is smaller than it was at the surface. Added up, since patches fold over each other.

// Smaller than this it does not get: the sun is a disc, and no lens brings it to a point.
const float SMALLEST = 0.05;

layout(location = 0) in float inSize;
layout(location = 1) flat in vec3 inColour;
layout(location = 0) out vec4 outLight;

void main() {
	outLight = vec4(inColour / max(abs(inSize), SMALLEST), 1.0);
}
