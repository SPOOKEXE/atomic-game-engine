// The waves of the body a pass draws, over its shore where it has one.
//
// Before this, include water-common.glsl and declare the uniform blocks `body` and `waves`
// and the images `shoreNow` and `shoreLast`, both a `sampler2DArray`.

#ifndef WATER_WAVES_GLSL
#define WATER_WAVES_GLSL

// Water round a ball has its own.
#ifndef WATER_ROW
#define WATER_ROW(index) waves.Row[index]
#endif
#define WATER_WAVE(index) WaterWave(WATER_ROW(index).Shape, WATER_ROW(index).Motion)
#define WATER_SHORE_NOW shoreNow
#define WATER_SHORE_LAST shoreLast
#include "engine-water.glsl"
#include "engine-water-shore.glsl"

WaterShore WaterShoreOf(WaterShoreRow row) {
	return WaterShore(row.Box.xy, ivec2(row.Maps.xy), row.Box.z, ivec2(row.Maps.zw), row.Box.w,
		row.Last.xy, greaterThan(row.Last.zw, vec2(0.5)), body.Row.NetWay.z);
}

// The surface point of the body that rests at `rest` (world X and Z), `later` seconds
// from now.
//
// @param fade The share of the authored wave height there, 1 at sea.
// @param grain As `WaterWaves` takes it.
WaterShoreSurface WaterWavesOver(vec2 rest, float fade, vec4 grain, float later) {
	int count = int(body.Row.Flow.w);
#ifdef WATER_ROUND
	// Rivers, their mouths and the rims of lakes have none.
	if (fade <= 0.0) count = 0;
#endif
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

// How much of the short waves a shore has ended there, 0 to 1, for `WaterChop`. The sheet on the
// beach is too thin for any.
float WaterChopShare(WaterShoreSurface over) {
	return over.IsShore ? smoothstep(-4.0, -0.5, over.Ground) * smoothstep(0.1, 0.7, over.Film) : 0.0;
}

// How much of a wave that breaks on its shore is under fresh foam, 0 to 1. In the water that
// is its front and its crest whole, and a few steps of its back, so that a breaker is a line
// and not a patch. On the ground only the edge of the sheet is white, a metre or two of it,
// and only while it runs up.
float WaterBreakerFoam(WaterShoreSurface over) {
	if (!over.IsShore) return 0.0;
	// From the crest, round the back to the trough and up the next front, 0 to 1.
	float since = fract(atan(-over.Phase.y, over.Phase.x) / 6.2831853);
	float tumbling = over.Phase.y > 0.0 ? smoothstep(-0.7, 0.2, over.Phase.x) : 1.0;
	float left = over.Phase.y > 0.0 ? 0.0 : exp(-9.0 * since);
	float cover = over.Broken * max(tumbling * step(0.0, over.Phase.y), left);
	// Over a bar out in the bay a wave only spills a little from its crest, and goes on.
	cover *= mix(1.0, 0.34, smoothstep(0.55, 1.5, -over.Ground));
	float onLand = smoothstep(-0.35, 0.05, over.Ground);
	if (onLand <= 0.0) return cover;
	float climbs = dot(over.Wave.Velocity.xz, over.Slope) / max(length(over.Slope), 1e-4);
	float edge = (1.0 - smoothstep(0.06, 0.24, over.Film)) * step(0.0, over.Film);
	// High up on a rock there is little of it left.
	float sheet = edge * mix(0.3, 1.0, smoothstep(0.0, 0.7, climbs)) *
				  (1.0 - 0.45 * smoothstep(0.7, 2.0, over.Ground));
	return mix(cover, sheet, onLand);
}

#endif
