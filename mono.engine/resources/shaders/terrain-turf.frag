#version 450
#extension GL_GOOGLE_include_directive : require

// One slice of far grass into the planes `gbuffer.frag` writes: the ground's own colours,
// where a tuft reaches as high as the slice.
layout(location = 0) in vec3 inNormal;
layout(location = 1) in vec3 inPlace;
layout(location = 2) in vec4 inPainted0;
layout(location = 3) in vec4 inPainted1;
layout(location = 4) in vec4 inPainted2;
layout(location = 5) in vec4 inPainted3;
layout(location = 6) in float inShore;
layout(location = 7) flat in float inAbove;

#define CROWN_ROWS_BINDING 3
#include "crown-sky.glsl"
#define TERRAIN_RULES 0
#include "terrain-weights.glsl"
#define TERRAIN_COLOURS 1
#define TERRAIN_MAPS 0
#define TERRAIN_RIVERS 4
#include "terrain-cover.glsl"
#define TERRAIN_TURF 2
#include "terrain-turf.glsl"
#include "foliage-surface.glsl"

void main() {
	vec3 normal = normalize(inNormal);
	vec4 painted[4] = vec4[4](inPainted0, inPainted1, inPainted2, inPainted3);
	TerrainCovers covers = TerrainCoversAt(inPlace, normal, painted, inShore);
	TurfStand stand = TurfStandAt(inPlace, covers.Ids, covers.Weights, TerrainFarShown(inPlace, covers), inShore);
	if (inAbove >= stand.Tall) discard;
	// Along the ground a pixel is far longer than wide, and the slices over each other hide
	// what that makes, so the mean of the two will do.
	float width = sqrt(length(covers.PlaceX) * length(covers.PlaceY));
	float tuft = TurfTuft(inPlace.xz + terrainRules.Anchor.xz, stand.Size, width);
	if (inAbove > stand.Tall * tuft) discard;
	TerrainSurface surface = TerrainCovered(inPlace, normal, covers);
	float share = inAbove / stand.Tall;
	vec3 light = TurfLight(stand, share, tuft) * TurfGrain(stand, inPlace.xz + terrainRules.Anchor.xz, width);
	WriteFoliage(
		surface.Colour * light, normal, surface.Roughness, mix(1.0, 0.7 + 0.3 * share, stand.Contrast) * surface.Openness, 0.0, 0.0,
		fract(inPlace.xz + terrainRules.Anchor.xz)
	);
	outMaterial.a = TERRAIN_SPECULAR - TERRAIN_SPECULAR * surface.Dullness;
}
