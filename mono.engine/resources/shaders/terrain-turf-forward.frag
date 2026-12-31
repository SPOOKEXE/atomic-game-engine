#version 450
#extension GL_GOOGLE_include_directive : require

// `terrain-turf.frag` for the pictures that have no G-buffer: far grass seen in a mirror or
// through a doorway or a wormhole, lit as `terrain-forward.frag` lights the ground under it.
#define CROWN_ROWS_BINDING 7
#define TERRAIN_CLIMATES 4
#define TERRAIN_MAPS 1
#define TERRAIN_RIVERS 8
#define TERRAIN_TURF_WITHIN
#include "terrain-turf-slice.glsl"
#include "terrain-lit.glsl"

layout(early_fragment_tests) in;

layout(location = 0) out vec4 outColour;

void main() {
	TerrainOnBodyOf(inPlace);
	TerrainSurface surface = TurfSurface(normalize(inNormal), dFdx(inPlace), dFdy(inPlace));
	surface.Scatter = SCATTER_NONE;
	outColour = TerrainLit(surface, inPlace);
}
