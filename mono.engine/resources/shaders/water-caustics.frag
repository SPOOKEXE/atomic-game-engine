#version 450

// How much light lands here: as many times what a flat surface lets through as the patch of
// light is smaller than it was at the surface. Added up, since patches fold over each other.

// Texels along a side of the picture.
const float CAUSTICS_SIDE = 512.0;

layout(location = 0) in vec2 inLeft;
layout(location = 1) flat in vec3 inColour;
layout(location = 0) out vec4 outLight;

void main() {
	vec2 right = dFdx(inLeft), down = dFdy(inLeft);
	float left = abs(right.x * down.y - right.y * down.x) * CAUSTICS_SIDE * CAUSTICS_SIDE;
	outLight = vec4(inColour * min(left, 24.0), 1.0);
}
