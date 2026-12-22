#version 450
#extension GL_GOOGLE_include_directive : require

// Depth alone, with the holes of the leaves.
layout(location = 0) in vec2 inTexCoord;

#include "foliage-cutout.glsl"

void main() {
	if (FoliageSample(inTexCoord).a < material.Surface.y) discard;
}
