// What a slice of far grass is at a pixel, for `terrain-turf-depth.frag`, which finds where tufts
// stand, and `terrain-turf.frag`, which colours what of them is seen. Both must find the same.
layout(location = 0) in vec3 inNormal;
// On the ground under the slice.
layout(location = 1) in vec3 inPlace;
layout(location = 2) in vec4 inPainted0;
layout(location = 3) in vec4 inPainted1;
layout(location = 4) in vec4 inPainted2;
layout(location = 5) in vec4 inPainted3;
layout(location = 6) in float inShore;
layout(location = 7) flat in float inAbove;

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
