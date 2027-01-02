// What a slice of far grass is at a pixel, for `terrain-turf-depth.frag`, which finds where tufts
// stand, and `terrain-turf.frag` and `terrain-turf-forward.frag`, which colour what of them is seen.
// All must find the same.
//
// A program with other bindings than the first two names its own before it includes this.
layout(location = 0) in vec3 inNormal;
// On the ground under the slice.
layout(location = 1) in vec3 inPlace;
layout(location = 2) in vec4 inPainted0;
layout(location = 3) in vec4 inPainted1;
layout(location = 4) in vec4 inPainted2;
layout(location = 5) in vec4 inPainted3;
layout(location = 6) in float inShore;
layout(location = 7) flat in float inAbove;

#ifndef TERRAIN_TURF_WITHIN
#define CROWN_ROWS_BINDING 4
#define TERRAIN_CLIMATES 3
#define TERRAIN_MAPS 0
#define TERRAIN_RIVERS 5
#define TERRAIN_TURF 2
#endif
#include "crown-sky.glsl"
#define TERRAIN_RULES 0
#include "terrain-weights.glsl"
#define TERRAIN_COLOURS 1
#include "terrain-cover.glsl"
#include "terrain-turf.glsl"

// Along the ground a pixel is far longer than wide, and the slices over each other hide
// what that makes, so the mean of the two will do.
float TurfWidth(vec3 placeX, vec3 placeY) {
	return sqrt(length(placeX) * length(placeY)) * terrainColours.Kind.y;
}

TerrainCovers TurfCovers(vec3 normal, vec3 placeX, vec3 placeY) {
	vec4 painted[4] = vec4[4](inPainted0, inPainted1, inPainted2, inPainted3);
	return TerrainCoversAt(inPlace, normal, painted, inShore, placeX, placeY);
}

TurfStand TurfStandOf(TerrainCovers covers) {
	return TurfStandAt(inPlace, covers.Ids, covers.Weights, TerrainFarShown(inPlace, covers), inShore);
}

// The ground's own colours in the tufts, whose top is lit and whose foot is in their shade.
TerrainSurface TurfSurface(vec3 normal, vec3 placeX, vec3 placeY) {
	float width = TurfWidth(placeX, placeY);
	CoverOn(CoverTiles(inPlace).First, inPlace);
	vec2 metres = CoverMetres(inPlace);
	TerrainCovers covers = TurfCovers(normal, placeX, placeY);
	TurfStand stand = TurfStandOf(covers);
	TerrainSurface surface = TerrainCovered(inPlace, normal, covers);
	float share = inAbove / stand.Tall;
	surface.Colour *= TurfLight(stand, share, TurfTuft(metres, stand.Size, width)) * TurfGrain(stand, metres, width);
	surface.Normal = normal;
	surface.Openness *= mix(1.0, 0.7 + 0.3 * share, stand.Contrast);
	return surface;
}
