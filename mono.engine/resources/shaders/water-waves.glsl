// The waves of the body a pass draws, over its shore where it has one.
//
// Before this, include water-common.glsl and declare the uniform blocks `body` and `waves`
// and the images `shoreNow` and `shoreLast`, both a `sampler2DArray`.

#ifndef WATER_WAVES_GLSL
#define WATER_WAVES_GLSL

#define WATER_WAVE(index) WaterWave(waves.Row[index].Shape, waves.Row[index].Motion)
#define WATER_SHORE_NOW shoreNow
#define WATER_SHORE_LAST shoreLast
#include "engine-water.glsl"
#include "engine-water-shore.glsl"

WaterShore WaterShoreOf(WaterShoreRow row) {
	return WaterShore(row.Box.xy, ivec2(row.Maps.xy), row.Box.z, body.Row.Place.w, ivec2(row.Maps.zw), row.Box.w);
}

// The surface point of the body that rests at `rest` (world X and Z), `later` seconds
// from now.
//
// @param fade The share of the authored wave height there, 1 at sea.
// @param grain As `WaterWaves` takes it.
WaterShoreSurface WaterWavesOver(vec2 rest, float fade, vec4 grain, float later) {
	int count = int(body.Row.Flow.w);
	WaterShore shore = WaterShoreOf(body.Row.Shore);
	if (WaterOverShore(shore, rest)) return WaterShoreWaves(shore, rest, count, grain, later);
	WaterShoreSurface open;
	open.Wave = WaterWaves(rest, count, fade, grain, later);
	open.IsShore = false;
	open.Ground = -body.Row.Place.w;
	open.Film = body.Row.Place.w + open.Wave.Offset.y;
	open.Slope = vec2(0.0);
	open.Broken = 0.0;
	open.Height = 0.0;
	open.Lost = 0.0;
	open.Phase = vec2(0.0);
	return open;
}

WaterShoreSurface WaterWavesOver(vec2 rest, float fade, float spacing) {
	return WaterWavesOver(rest, fade, vec4(1.0, 0.0, spacing, spacing), 0.0);
}

// How much of a wave that breaks on its shore is under foam, 0 to 1: its front and its
// crest whole, its back less and less, and the lip of the sheet that runs up.
float WaterBreakerFoam(WaterShoreSurface over) {
	if (!over.IsShore) return 0.0;
	// From the crest, round the back to the trough and up the next front, 0 to 1.
	float since = fract(atan(-over.Phase.y, over.Phase.x) / 6.2831853);
	float tumbling = over.Phase.y > 0.0 ? smoothstep(-0.7, 0.2, over.Phase.x) : 1.0;
	float left = over.Phase.y > 0.0 ? 0.0 : exp(-5.0 * since);
	float cover = over.Broken * max(tumbling * step(0.0, over.Phase.y), left);
	// On ground over the still water it is a sheet, and bubbles that have no depth under them
	// burst: the ground shows between them soon. High up on a rock there is little of it left.
	cover *= 1.0 - 0.38 * smoothstep(-0.1, 0.4, over.Ground) - 0.4 * smoothstep(0.7, 2.0, over.Ground);
	float lip = (1.0 - smoothstep(0.03, 0.15, over.Film)) * step(0.0, over.Film);
	return max(cover, 0.45 * lip * smoothstep(-0.6, 0.0, over.Ground));
}

#endif
