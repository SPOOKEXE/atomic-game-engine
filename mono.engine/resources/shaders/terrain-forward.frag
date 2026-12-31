#version 450
#extension GL_GOOGLE_include_directive : require

// Lights smooth ground where it is drawn, for the pictures that have no G-buffer:
// mirrors, doorways and wormholes. The sun, its near shadow map, the sky and fog.
layout(location = 0) in vec3 inNormal;
layout(location = 1) in vec3 inPlace;
layout(location = 2) in vec4 inPainted0;
layout(location = 3) in vec4 inPainted1;
layout(location = 4) in vec4 inPainted2;
layout(location = 5) in vec4 inPainted3;
layout(location = 6) in float inShore;

layout(location = 0) out vec4 outColour;

#define CROWN_ROWS_BINDING 5
#include "crown-sky.glsl"
#define TERRAIN_RULES 0
#define TERRAIN_CLIMATES 4
#include "terrain-weights.glsl"
#define TERRAIN_COLOURS 1
#define TERRAIN_MAPS 1
#define TERRAIN_RIVERS 6
#include "terrain-cover.glsl"
#define TERRAIN_TURF 3
#include "terrain-turf.glsl"
#include "terrain-lit.glsl"

void main() {
	vec3 normal = TerrainRelief(inPlace, normalize(inNormal), dFdx(inPlace), dFdy(inPlace));
	vec4 painted[4] = vec4[4](inPainted0, inPainted1, inPainted2, inPainted3);
	TerrainCovers covers = TerrainCoversAt(inPlace, normal, painted, inShore);
	TerrainSurface surface = TerrainCovered(inPlace, normal, covers);
	surface.Colour *= TurfGround(inPlace, covers, inShore);
	outColour = TerrainLit(surface, inPlace);
}
