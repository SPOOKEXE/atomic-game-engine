#version 450
#extension GL_GOOGLE_include_directive : require

// Writes smooth ground into the planes `gbuffer.frag` writes.
layout(location = 0) in vec3 inNormal;
layout(location = 1) in vec3 inPlace;
layout(location = 2) in vec4 inPainted[4];
layout(location = 6) in float inShore;

#define TERRAIN_RULES 0
#include "terrain-weights.glsl"
#define TERRAIN_COLOURS 1
#define TERRAIN_MAPS 0
#define TERRAIN_RIVERS 2
#include "terrain-cover.glsl"
#define TERRAIN_TURF 2
#include "terrain-turf.glsl"
#include "foliage-surface.glsl"

void main() {
	vec3 normal = normalize(inNormal);
	TerrainCovers covers = TerrainCoversAt(inPlace, normal, inPainted, inShore);
	TerrainSurface surface = TerrainCovered(inPlace, normal, covers);
	surface.Colour *= TurfFloor(TurfStandAt(inPlace, covers.Ids, covers.Weights, covers.FarShare, inShore));
	WriteFoliage(
		surface.Colour, surface.Normal, surface.Roughness, surface.Openness, 0.0, 0.0,
		fract(inPlace.xz + terrainRules.Anchor.xz)
	);
	outEmissive.a = PackScatter(surface.Scatter, ScatterNoise(gl_FragCoord.xy));
	outMaterial.a = TERRAIN_SPECULAR - TERRAIN_SPECULAR * surface.Dullness;
}
