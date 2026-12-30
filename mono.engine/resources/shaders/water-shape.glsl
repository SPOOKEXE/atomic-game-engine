// Where a surface is and what a pixel of it can show, for every pass that draws one.
//
// Before this, declare the uniform block `view` and what water-waves.glsl asks for.

#ifndef WATER_SHAPE_GLSL
#define WATER_SHAPE_GLSL

#include "river-switch.glsl"
#include "water-waves.glsl"

// How much of the surface is there: nothing outside its shore, on dry cells and where
// another body draws it, and less where a river fades into the water it runs into or into
// the paint on the ground far off. What falls gives way to nothing until it is down.
//
// @param up How far the surface at rest faces up, 1 for level water.
// @param width Metres across a river or pond the ground is painted with, or 0.
float WaterShown(vec2 rest, vec3 water, float up, float width) {
	int kind = int(body.Row.Extent.w);
	if ((kind == WATER_RECTANGLE || kind == WATER_ELLIPSE) &&
		WaterEdge(body.Row, WaterToLocal(body.Row, rest)) < -0.01)
		return 0.0;
	if (kind == WATER_CELLS && (water.y < 1e-3 || water.x > 0.999)) return 0.0;
	vec3 place = vec3(rest.x, water.z, rest.y);
	float shown = kind == WATER_RIVER ? 1.0 - WaterJoined(body.Row, place, water.x) * smoothstep(0.45, 0.8, up) : 1.0;
#ifdef WATER_ROUND_RIVER
	// On a ball no axis is the way up, so what counts is how far off it is.
	vec3 off = vec3(length(place - view.Row.Eye.xyz), 0.0, 0.0);
#else
	vec3 off = place - view.Row.Paint.xyz;
#endif
	return width > 0.0 ? shown * RiverSwitch(width, off, view.Row.Paint.w).y : shown;
}

// Where in its channel water is, for its ripples, from what `water-surface.vert` hands
// over. Zero on every other water.
vec3 WaterChannel(vec4 channel, vec3 water) {
	return int(body.Row.Extent.w) == WATER_RIVER ? vec3(channel.xy, max(water.y, 0.02)) : vec3(0.0);
}

// How far off water `distance_` metres from the eye counts as. With parallel rays the
// eye stands far behind the camera, and only what the picture shows counts.
float WaterAway(float distance_) {
	return view.Row.Images.w > 0.0 ? view.Row.Images.w : distance_;
}

// Metres of water one pixel covers, `distance_` metres off along `eye`. Never the full
// length near the horizon, since the waves there turn their faces to the eye.
float WaterFootprint(float distance_, vec3 eye) {
	return WaterAway(distance_) * view.Row.Images.z / max(abs(eye.y), 0.08);
}

// The pixel's shape for `WaterWaves`: `footprint` metres away from the eye and less
// from side to side. Waves that run across the view show far beyond those that run
// along it, so they do not all end at one distance. Three pixels wide, since the
// glints on a wave are narrower than it and would flicker as the eye moves.
vec4 WaterGrain(float distance_, vec3 eye, float footprint) {
	vec2 away = eye.xz / max(length(eye.xz), 1e-4);
	return vec4(away, footprint, min(3.0 * WaterAway(distance_) * view.Row.Images.z, footprint));
}

// `WaterFootprint` for ripples and gusts, which lie as flat as the water at rest: the full
// length, or whole gusts would fall between two rows and flicker as the eye moves.
float WaterRippleFootprint(float distance_, vec3 eye) {
	return WaterAway(distance_) * view.Row.Images.z / max(abs(eye.y), 0.0005);
}

// The slope of the surface at rest and of the waves on it, together.
vec3 WaterWaveNormal(vec3 rest, vec3 wave) {
	return normalize(normalize(rest) / max(rest.y, 0.05) + vec3(wave.x, 0.0, wave.z) / max(wave.y, 0.05));
}

#endif
