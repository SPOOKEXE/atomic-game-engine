#version 450
#extension GL_GOOGLE_include_directive : require

// Writes a plant's surface into the planes `gbuffer.frag` writes.
layout(location = 0) in vec3 inNormal;
layout(location = 1) in vec2 inTexCoord;
layout(location = 2) in vec4 inColour;
layout(location = 3) flat in uint inFade;
layout(location = 4) in float inLeaf;
layout(location = 5) in float inShaded;
layout(location = 6) in vec3 inStill;
layout(location = 7) flat in vec3 inSkin;
layout(location = 8) flat in float inMiddle;

#include "foliage-surface.glsl"
#include "foliage-cutout.glsl"
#include "foliage-detail.glsl"

void main() {
	vec4 colour = FoliageSample(inTexCoord);
	float open = inColour.a, shaded = inShaded;
	FoliageSettle(open, shaded, inTexCoord.y, inMiddle);
	FoliageClose close = FoliageDetail(
		colour.rgb * inColour.rgb, FoliageSide(normalize(inNormal)), material.Surface.x, open,
		inStill, FoliagePictured() ? vec3(-1.0, inSkin.yz) : inSkin, inTexCoord
	);
	if (close.Hole || FoliageGone(inFade, inSkin) || colour.a < material.Surface.y) discard;
	// What lets any light through must not round to bark.
	float through = material.Surface.z * inLeaf;
	if (through > 0.0) through = max(through, 1.0 / 255.0);
	WriteFoliage(
		close.Albedo,
		close.Normal,
		close.Roughness,
		close.Open,
		shaded,
		through,
		inTexCoord
	);
}
