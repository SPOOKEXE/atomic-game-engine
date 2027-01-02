#version 450
#extension GL_GOOGLE_include_directive : require

// Depth alone, with the holes of the leaves.
layout(location = 0) in vec2 inTexCoord;
layout(location = 1) flat in vec3 inSkin;
layout(location = 2) in vec2 inAcross;
layout(location = 3) flat in vec3 inRoot;
layout(location = 4) flat in uint inFade;

#include "foliage-cutout.glsl"
#include "foliage-thin.glsl"

void main() {
	if (FoliageThinned(inFade, inAcross, inRoot) || FoliageCutOut(inTexCoord, inSkin)) discard;
}
