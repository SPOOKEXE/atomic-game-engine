// Where the water ends on flat ground whose shape its waves know nothing of: a sea past the
// box of its shore, one without `ShoreWaves`, a lake on a beach.
//
// Such waves go on as high as they are over deep water. On sand that climbs a hand in ten
// steps each trough would lay a piece of it bare and each crest throw a sheet on dry land,
// so it is the still water, and how it laps, that says where the sand is under. A face that
// is steep, a rock or a hull, is left to the waves.
//
// Before this, include water-waves.glsl and engine-noise.glsl.

#ifndef WATER_LEVEL_GLSL
#define WATER_LEVEL_GLSL

// The share of what waves wash up a shore that still water laps up and down by.
const float LEVEL_LAPS = 0.12;
// Metres of trough too shallow to bare anything one could see: `LEAST_SHALLOW_WASH` in
// WaterNodes.cpp is twice that.
const float LEVEL_LEAST = 0.05;

// Metres over the water at rest that it stands at by `place`, on a shore it laps at. It goes
// with the longest wave, and not in one line.
float WaterLap(vec2 place) {
	if (int(body.Row.Flow.w) < 1) return 0.0;
	float late = 9.0 * LookNoise(vec3(place * 0.03, 17.0)) + 2.0 * LookNoise(vec3(place * 0.17, 29.0));
	return LEVEL_LAPS * body.Row.Wind.z * sin(waves.Row[0].Motion.z + late);
}

// How far the waves are seen and not the still water under them, 0 to 1, where they stand
// `height` metres over ground that the still water decides on. One turns into the other over
// a hand's breadth or two, or a trough would have an edge.
float WaterTakesOver(float height) {
	return smoothstep(0.0, 0.25, height);
}

// How much of the ground under `place` no map of a shore knows, 0 to 1.
float WaterUnmapped(vec2 place) {
	WaterShoreRow row = body.Row.Shore;
	float band = min(row.Maps.x, row.Maps.y) * row.Box.z * SHORE_EDGE_SHARE;
	vec2 known = smoothstep(vec2(0.0), vec2(max(band, 1e-3)), WaterShoreInside(row, place));
	return 1.0 - (row.Box.w >= 1.0 ? known.x : mix(known.y, known.x, row.Box.w));
}

// How far the still water and not the waves say what is under, 0 to 1.
//
// @param facing The way the solid seen there faces.
// @param depth Metres of still water over it.
// @param share The wave share there.
float WaterLevels(vec2 place, vec3 facing, float depth, float share) {
	int kind = int(body.Row.Extent.w);
	float reach = 0.5 * body.Row.Wind.z * share;
	if (kind == WATER_RIVER || kind == WATER_CELLS || reach < LEVEL_LEAST) return 0.0;
	return smoothstep(0.75, 0.92, facing.y) * (1.0 - smoothstep(reach, 3.0 * reach, depth)) * WaterUnmapped(place);
}

#endif
