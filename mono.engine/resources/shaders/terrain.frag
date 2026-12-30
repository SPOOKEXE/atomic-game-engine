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

#define CROWN_ROWS_BINDING 4
#include "crown-sky.glsl"
#define TERRAIN_RULES 0
#define TERRAIN_CLIMATES 3
#include "terrain-weights.glsl"
#define TERRAIN_COLOURS 1
#define TERRAIN_MAPS 0
#define TERRAIN_RIVERS 5
#include "terrain-cover.glsl"
#define TERRAIN_TURF 2
#include "terrain-turf.glsl"
#include "foliage-surface.glsl"

void main() {
	vec3 normal = TerrainRelief(inPlace, normalize(inNormal), dFdx(inPlace), dFdy(inPlace));
	vec4 painted[4] = vec4[4](inPainted0, inPainted1, inPainted2, inPainted3);
	TerrainCovers covers = TerrainCoversAt(inPlace, normal, painted, inShore);
	TerrainSurface surface = TerrainCovered(inPlace, normal, covers);
	TurfStand stand = TurfStandAt(inPlace, covers.Ids, covers.Weights, TerrainFarShown(inPlace, covers), inShore);
	float width = sqrt(length(covers.PlaceX) * length(covers.PlaceY));
	TerrainTiles tiles = CoverTiles(inPlace);
	vec2 metres = CoverMetres(inPlace);
	float grain = TurfGrain(stand, metres, width);
	if (tiles.Share > 0.0) {
		CoverOn(tiles.Second, inPlace);
		grain = mix(grain, TurfGrain(stand, CoverMetres(inPlace), width), tiles.Share);
	}
	surface.Colour *= TurfFloor(stand) * grain;
	WriteFoliage(
		surface.Colour, surface.Normal, surface.Roughness, surface.Openness, 0.0, 0.0,
		fract(metres)
	);
	outEmissive.a = PackScatter(surface.Scatter, ScatterNoise(gl_FragCoord.xy));
	outMaterial.a = TERRAIN_SPECULAR - TERRAIN_SPECULAR * surface.Dullness;
}
