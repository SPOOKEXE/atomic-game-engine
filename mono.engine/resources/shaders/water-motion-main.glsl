// What an upscaler should know about a water pixel: how far the water in it went on the
// screen, and how much of what it shows does not go along.
//
// Waves lift and carry the surface, and `velocity` has that with the camera's motion.
// But their crests run on over the water, and so do ripples, each at a speed of its own
// that no motion vector follows. `mark` tells the upscaler to lean less on frames before
// where they are steep enough to see and quick enough to have moved on. Calm water, water
// whose clock stands still and water too far off to show a ripple keep their whole history.

#include "water-common.glsl"
#include "water-micro-normal.glsl"
#include "screen-motion.glsl"

#ifndef WATER_ROUND
layout(location = 0) in vec3 inWorld;
layout(location = 1) in vec2 inRest;
layout(location = 2) in vec4 inFlow;
layout(location = 3) in vec3 inWater;
layout(location = 4) in vec3 inNormal;
layout(location = 5) in vec4 inChannel;
layout(location = 6) in float inWidth;
#endif

layout(location = 0) out float outMark;
layout(location = 1) out vec2 outVelocity;

layout(set = 2, binding = 0) uniform sampler2D linearDepth;
layout(set = 2, binding = 1) uniform sampler2DArray shoreNow;
layout(set = 2, binding = 2) uniform sampler2DArray shoreLast;

#ifdef WATER_ROUND
#include "water-round.glsl"
#else
layout(set = 3, binding = 0) uniform View {
	WaterView Row;
} view;
layout(set = 3, binding = 1) uniform Body {
	WaterBodyRow Row;
} body;
layout(set = 3, binding = 2) uniform Waves {
	WaterWaveRow Row[WATER_MAXIMUM_WAVES];
} waves;
#endif
layout(set = 3, binding = 3) uniform Motion {
	// This frame's camera and the last one's, neither jittered. Round a ball they see from the
	// frame of the anchor.
	mat4 Now;
	mat4 Before;
	// x seconds the water moved on since the last frame.
	vec4 Clock;
} motion;

#include "water-shape.glsl"

// Radians a wave turns in a frame from which none of the frames before is worth keeping.
const float TURNED = 0.1;
// The slopes that move, as a standard deviation, that show next to nothing and as much
// as counts.
const float CALM = 0.004;
const float ROUGH = 0.03;

// How much a wave that turns at `rate` radians a second has moved on since the last frame.
float Turned(float rate) {
	return clamp(abs(rate) * motion.Clock.x / TURNED, 0.0, 1.0);
}

void main() {
#ifdef WATER_ROUND
	WaterGoRound();
#endif
	// Of a river that has run into a lake the foam of its fall still floats on, and hides the lake.
	bool floats = int(body.Row.Extent.w) == WATER_RIVER && inChannel.w > 0.02;
	if (!floats && WaterShown(inRest, inWater, inNormal.y, inWidth) < 0.004) discard;
	// Only the surface that was drawn here: the depth it wrote is its own.
	float axial = dot(view.Row.CameraDepth, vec4(inWorld, 1.0));
	if (abs(texelFetch(linearDepth, ivec2(gl_FragCoord.xy), 0).r - axial) > 0.001 + 0.0001 * axial) discard;

	vec3 toEye = view.Row.Eye.xyz - inWorld;
	float distance_ = length(toEye);
	vec3 eye = toEye / max(distance_, 1e-4);
	vec4 grain = WaterGrain(distance_, eye, WaterFootprint(distance_, eye));
	float rippled = WaterRippleFootprint(distance_, eye);
	float slopes = 0.0;
	// How far the waves moved this point of the water since the last frame.
	vec3 moved = vec3(0.0);
	WaterShoreSurface over = WaterWavesOver(inRest, inWater.x, grain, 0.0);
	if (over.IsShore) {
		WaterSurface before = WaterWavesOver(inRest, inWater.x, grain, -motion.Clock.x).Wave;
		moved = over.Wave.Offset - before.Offset;
		vec2 turned = over.Wave.Normal.xz / max(over.Wave.Normal.y, 0.05) - before.Normal.xz / max(before.Normal.y, 0.05);
		slopes = dot(turned, turned) / (TURNED * TURNED);
	}
	for (int index = 0; !over.IsShore && index < int(body.Row.Flow.w); index++) {
		vec4 shape = waves.Row[index].Shape, runs = waves.Row[index].Motion;
		float rise = shape.w * inWater.x * WaterWaveSeen(shape.xy, shape.z, grain);
		float moves = shape.z * rise * Turned(runs.y);
		slopes += 0.5 * moves * moves;
		// `WaterWaves` at this frame's clock less itself at the last one's.
		float angle = shape.z * dot(shape.xy, inRest) + runs.z, before = angle + runs.y * motion.Clock.x;
		float along = rise * runs.x * (sin(before) - sin(angle));
		moved += vec3(shape.x * along, rise * (cos(angle) - cos(before)), shape.y * along);
	}
	// What is drawn on the water, its ripples, goes up and down with it and stays where it
	// is on the map. So this is how far the surface rose here, not where its water went.
	vec3 normal = WaterWaveNormal(inNormal, over.Wave.Normal);
	float rose = moved.y + dot(normal.xz, moved.xz) / max(normal.y, 0.05);
#ifdef WATER_ROUND
	outVelocity = ScreenMotion(motion.Now * (waterThere * vec4(inWorld, 1.0)),
		motion.Before * (waterThere * vec4(inWorld.x, inWorld.y - rose, inWorld.z, 1.0)));
#else
	outVelocity = ScreenMotion(motion.Now * vec4(inWorld, 1.0),
		motion.Before * vec4(inWorld.x, inWorld.y - rose, inWorld.z, 1.0));
#endif
	outMark = 0.0;
	if (motion.Clock.x <= 0.0) return;
	// The ripples of `WaterMicroNormal`, with what a current stirs up.
	float strength = body.Row.Look.z * (1.0 + inFlow.w * 2.0);
	float current = length(inFlow.xz);
	vec3 channel = WaterChannel(inChannel, inWater);
	float stress = RippleWindStress(RippleWind(inWorld.xz, body.Row.Wind.xy, view.Row.Eye.w, rippled)) *
					   ChannelCalm(channel, current) +
				   0.006 * clamp(current * 0.6 - 0.1, 0.0, 1.0);
	// And of `WaterChop`.
	float chop = WaterChopShare(over);
	int first = chop > 0.0 ? -CHOP_BANDS : 0;
	float metres = RIPPLE_LONGEST * pow(RIPPLE_STEP, float(first));
	for (int index = first; index < RIPPLE_BANDS; index++) {
		float waveNumber = 6.2831853 / metres;
		float moves = strength * (index < 0 ? chop : 1.0) * RippleSeen(metres, rippled) * Turned(sqrt(9.81 * waveNumber));
		slopes += moves * moves * RippleBandSlope(waveNumber, stress);
		metres *= RIPPLE_STEP;
	}
	// Those that stand in a channel only sway.
	metres = STANDING_LONGEST;
	for (int index = 0; index < STANDING_BANDS && channel.z > 0.0; index++) {
		float waveNumber = 6.2831853 / metres;
		float moves = strength * RippleSeen(metres, rippled) * Turned(0.2 * sqrt(9.81 * waveNumber));
		slopes += moves * moves * StandingBandSlope(waveNumber, current, channel.z);
		metres *= RIPPLE_STEP;
	}
	outMark = smoothstep(CALM, ROUGH, sqrt(slopes));
	// White water and the rings of rain come and go within a few frames.
	outMark = max(outMark, max(max(inFlow.w, inChannel.w), WaterBreakerFoam(over)) * Turned(4.0));
	if (over.IsShore) {
		// So does the wash on a beach: its foam runs over ground that lies still under it, so no
		// one motion holds for both.
		float ran = length(over.Wave.Velocity.xz) * motion.Clock.x / max(rippled, 1e-4);
		outMark = max(outMark, 0.8 * smoothstep(0.3, 1.5, ran) * smoothstep(-0.6, 0.1, over.Ground) *
								   smoothstep(0.02, 0.08, over.Film));
	}
	outMark = max(outMark, min(view.Row.Images.y, 1.0) * min(body.Row.Look.z, 1.0) *
							   clamp(0.057 / max(rippled, 1e-4) - 1.0, 0.0, 1.0));
}
