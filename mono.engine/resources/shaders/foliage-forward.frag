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
layout(location = 7) in vec3 inStill;
layout(location = 8) flat in vec3 inSkin;
layout(location = 9) flat in float inMiddle;

#define FOLIAGE_MATERIAL_BINDING 3
#include "foliage-cutout.glsl"
#include "foliage-detail.glsl"
layout(set = 2, binding = 1) uniform sampler2D shadowImage;
#define PORTAL_BEAM_SAMPLER_BINDING 2
#define WEATHER_SHADOW_SAMPLER_BINDING 3
#define CROWN_ROWS_BINDING 4
#include "plant-picture.glsl"

void main() {
	vec4 colour = FoliageSample(inTexCoord);
	float open = inColour.a, shaded = inShaded;
	FoliageSettle(open, shaded, inTexCoord.y, inMiddle);
	FoliageClose close = FoliageDetail(
		colour.rgb * inColour.rgb, FoliageSide(normalize(inNormal)), material.Surface.x, open,
		inStill, FoliagePictured() ? vec3(-1.0, inSkin.yz) : inSkin, inTexCoord
	);
	if (close.Hole || FoliageGone(inFade, inSkin) || colour.a < material.Surface.y) discard;
	ShowPlant(
		inWorld,
		close.Albedo,
		close.Normal,
		close.Roughness,
		close.Open,
		shaded,
		material.Surface.z * inLeaf
	);
}
