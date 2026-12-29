#version 450
#extension GL_GOOGLE_include_directive : require

// Writes smooth ground into the planes `gbuffer.frag` writes.
layout(location = 0) in vec3 inNormal;
layout(location = 1) in vec3 inPlace;
layout(location = 2) in vec4 inPainted0;
layout(location = 3) in vec4 inPainted1;
layout(location = 4) in vec4 inPainted2;
layout(location = 5) in vec4 inPainted3;
layout(location = 6) in float inShore;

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
	TerrainSurface surface = TerrainCovered(inPlace, normal, covers);
	TurfStand stand = TurfStandAt(inPlace, covers.Ids, covers.Weights, TerrainFarShown(inPlace, covers), inShore);
	float width = sqrt(length(covers.PlaceX) * length(covers.PlaceY));
	surface.Colour *= TurfFloor(stand) * TurfGrain(stand, inPlace.xz + terrainRules.Anchor.xz, width);
	WriteFoliage(
		surface.Colour, surface.Normal, surface.Roughness, surface.Openness, 0.0, 0.0,
		fract(inPlace.xz + terrainRules.Anchor.xz)
	);
	outEmissive.a = PackScatter(surface.Scatter, ScatterNoise(gl_FragCoord.xy));
	outMaterial.a = TERRAIN_SPECULAR - TERRAIN_SPECULAR * surface.Dullness;
}
