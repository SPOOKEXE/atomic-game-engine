#version 450
#extension GL_GOOGLE_include_directive : require

// Lights a plant where it is drawn, for the pictures that have no G-buffer:
// mirrors, doorways and wormholes.
layout(location = 0) in vec3 inNormal;
layout(location = 1) in vec2 inTexCoord;
layout(location = 2) in vec4 inColour;
layout(location = 3) flat in uint inFade;
layout(location = 4) in float inLeaf;
layout(location = 5) in float inShaded;
layout(location = 6) in vec3 inWorld;

#define FOLIAGE_MATERIAL_BINDING 3
#include "foliage-cutout.glsl"
layout(set = 2, binding = 1) uniform sampler2D shadowImage;
#define PORTAL_BEAM_SAMPLER_BINDING 2
#define WEATHER_SHADOW_SAMPLER_BINDING 3
#define CROWN_ROWS_BINDING 4
#include "plant-picture.glsl"

void main() {
	if (FoliageFaded(inFade)) discard;
	vec4 colour = FoliageSample(inTexCoord);
	if (colour.a < material.Surface.y) discard;
	ShowPlant(
		inWorld,
		colour.rgb * inColour.rgb,
		FoliageSide(normalize(inNormal)),
		material.Surface.x,
		inColour.a,
		inShaded,
		material.Surface.z * inLeaf
	);
}
