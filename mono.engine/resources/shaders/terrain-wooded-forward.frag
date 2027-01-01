#version 450
#extension GL_GOOGLE_include_directive : require

// `terrain-wooded.frag` for the pictures that have no G-buffer, lit as `terrain-forward.frag` lights ground
// without woods.
#define CROWN_ROWS_BINDING 8
#include "crown-sky.glsl"
#define TERRAIN_ONLY_ROUND
#define GROUND_SMALL
#define TERRAIN_RULES 0
#define TERRAIN_CLIMATES 4
#define TERRAIN_WOODS_WITHIN
#define TERRAIN_WOODS_TABLE 7
#include "terrain-weights.glsl"
#define TERRAIN_COLOURS 1
#define TERRAIN_TURF_WITHIN
#define TERRAIN_MAPS 1
#define TERRAIN_RIVERS 9
#include "terrain-cover.glsl"
#include "terrain-turf.glsl"
#include "terrain-wooded-ground.glsl"
#include "terrain-lit.glsl"

layout(location = 0) out vec4 outColour;

void main() {
	vec2 metres;
	outColour = TerrainLit(WoodedGround(metres), inPlace);
}
