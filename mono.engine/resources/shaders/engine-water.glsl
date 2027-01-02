// The water surface: the twin of `EvaluateWaves` in engine/water/Waves.hpp.
//
// Line for line the same sums in the same order, on phases the processor has
// already reduced. A change here is a change there, and
// `engine.render.water-waves-gpu` compares the two on a device.
//
// The includer declares where the rows are, before including this:
//   #define WATER_WAVE(index) waves.Rows[index]
// and, where it wants what `WaterLostSlope` says with them, WATER_WAVES_LOST as a variable for that.

#ifndef ENGINE_WATER_GLSL
#define ENGINE_WATER_GLSL

// One wave, as `render::WaterWaveRow` packs it.
struct WaterWave {
	// Direction over X and Z, radians per metre, metres of amplitude.
	vec4 Shape;
	// Sharpness, radians per second, phase, phase once it faces a wall. Round a ball the last
	// is another, see engine-water-round.glsl.
	vec4 Motion;
};

struct WaterSurface {
	vec3 Offset;
	vec3 Normal;
	vec3 Velocity;
	// How much the surface is squeezed together, 0 flat to 1 about to break.
	float Crowding;
};

// How much of a wave is left where the surface is sampled every `grain.w` metres, and
// every `grain.z` metres along the unit direction `grain.xy`: half at three samples a
// wave, nothing at two. Coarser samples would only alias it.
float WaterWaveSeen(vec2 direction, float waveNumber, vec4 grain) {
	float across = direction.x * grain.y - direction.y * grain.x;
	float spacing = length(vec2(dot(direction, grain.xy) * grain.z, across * grain.w));
	return clamp(6.2831853 / max(waveNumber * spacing, 1e-6) - 2.0, 0.0, 1.0);
}

// The surface point that rests at `rest` (world X and Z), every amplitude scaled
// by `fade`, for the first `count` waves, those left out that samples of `grain`
// cannot show, `later` seconds from now.
WaterSurface WaterWaves(vec2 rest, int count, float fade, vec4 grain, float later) {
	WaterSurface surface;
	surface.Offset = vec3(0.0);
	surface.Velocity = vec3(0.0);
	float xx = 0.0, xy = 0.0, xz = 0.0, zz = 0.0, zy = 0.0;
#ifdef WATER_WAVES_LOST
	WATER_WAVES_LOST = 0.0;
#endif
	for (int index = 0; index < count; index++) {
		WaterWave wave = WATER_WAVE(index);
		vec2 direction = wave.Shape.xy;
		float waveNumber = wave.Shape.z;
		float seen = WaterWaveSeen(direction, waveNumber, grain);
#ifdef WATER_WAVES_LOST
		float whole = waveNumber * wave.Shape.w * fade;
		WATER_WAVES_LOST += whole * whole * 0.5 * (1.0 - seen * seen);
#endif
		float angle = waveNumber * dot(direction, rest) + wave.Motion.z - wave.Motion.y * later;
		float sine = sin(angle);
		float cosine = cos(angle);
		float rise = wave.Shape.w * fade * seen;
		float reach = rise * wave.Motion.x;
		surface.Offset += vec3(-direction.x * reach * sine, rise * cosine, -direction.y * reach * sine);
		float squeeze = reach * waveNumber * cosine;
		float slope = rise * waveNumber * sine;
		xx -= squeeze * direction.x * direction.x;
		xz -= squeeze * direction.x * direction.y;
		zz -= squeeze * direction.y * direction.y;
		xy -= slope * direction.x;
		zy -= slope * direction.y;
		float turning = wave.Motion.y;
		surface.Velocity +=
			vec3(direction.x * reach * cosine, rise * sine, direction.y * reach * cosine) * turning;
	}
	vec3 normal =
		vec3(xz * zy - (1.0 + zz) * xy, (1.0 + zz) * (1.0 + xx) - xz * xz, xz * xy - zy * (1.0 + xx));
	surface.Normal = normalize(normal);
	surface.Crowding = clamp(1.0 - normal.y, 0.0, 1.0);
	return surface;
}

// The same with samples `spacing` metres apart every way.
WaterSurface WaterWaves(vec2 rest, int count, float fade, float spacing) {
	return WaterWaves(rest, count, fade, vec4(1.0, 0.0, spacing, spacing), 0.0);
}

// The share of the authored wave height `edge` metres from the shore, the twin
// of `ShoreFadeAt` in engine/water/WaterField.hpp.
float WaterShoreFade(float edge, float fadeMetres) {
	if (fadeMetres <= 0.0) return 1.0;
	float share = clamp(edge / fadeMetres, 0.0, 1.0);
	return share * share * (3.0 - 2.0 * share);
}

#endif
