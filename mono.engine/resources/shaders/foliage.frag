#version 450
#extension GL_GOOGLE_include_directive : require

// Writes a plant's surface into the planes `gbuffer.frag` writes.
layout(location = 0) in vec3 inNormal;
layout(location = 1) in vec2 inTexCoord;
layout(location = 2) in vec4 inColour;
layout(location = 3) flat in uint inFade;
layout(location = 4) in float inLeaf;
layout(location = 5) in float inShaded;

#include "foliage-surface.glsl"
#include "foliage-cutout.glsl"

void main() {
	if (FoliageFaded(inFade)) discard;
	vec4 colour = FoliageSample(inTexCoord);
	if (colour.a < material.Surface.y) discard;
	// What lets any light through must not round to bark.
	float through = material.Surface.z * inLeaf;
	if (through > 0.0) through = max(through, 1.0 / 255.0);
	WriteFoliage(
		colour.rgb * inColour.rgb,
		FoliageSide(inNormal),
		material.Surface.x,
		inColour.a,
		inShaded,
		through,
		inTexCoord
	);
}
