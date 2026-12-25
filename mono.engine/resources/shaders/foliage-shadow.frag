#version 450
#extension GL_GOOGLE_include_directive : require

// Depth alone, with the holes of the leaves.
layout(location = 0) in vec2 inTexCoord;
layout(location = 1) flat in vec3 inSkin;

#include "foliage-cutout.glsl"

void main() {
	if (FoliageCutOut(inTexCoord, inSkin)) discard;
}
