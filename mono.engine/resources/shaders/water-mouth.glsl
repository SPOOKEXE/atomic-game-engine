// The water of rivers in the sea or the lake they end in: how much of what is at a place came down a
// river, the earth in it, its current, and how far the waves there have died down.
//
// The twin of `water::MouthWaterOf`, which says what the numbers mean.
//
// Before this, include water-round-rows.glsl and declare the block `rows` with `WaterRoundRows` in it.
#ifndef WATER_MOUTH_GLSL
#define WATER_MOUTH_GLSL

#include "river-silt.glsl"

// The light that the last of a plume sends back.
const vec3 MOUTH_THIN = vec3(0.028, 0.092, 0.082);

struct WaterMouths {
	float Own, Silt, Covered, Waves, Out;
	vec2 Flow;
	// What a steep river beat up: xy where that is, down the stream and beside it, z how wide it is
	// there, w how much, as `WaterRibbon::Channel` has it.
	vec4 Foam;
};
const WaterMouths NO_MOUTHS = WaterMouths(0.0, 0.0, 0.0, 1.0, 1.0, vec2(0.0), vec4(0.0));

// How the sea stirs a plume: x and y the way a band of it goes, z how wide that is in lengths of the
// plume, w how often it comes by in the time after which the clock of the water starts over.
const vec4 MOUTH_STIRS[6] = vec4[6](
	vec4(0.8829476, 0.4694716, 0.62, 1.0), vec4(-0.2272021, 0.9738476, 0.37, -1.0),
	vec4(0.6216100, -0.7833269, 0.21, 2.0), vec4(0.9950042, 0.0998334, 0.118, -2.0),
	vec4(0.3623578, 0.9320391, 0.066, 3.0), vec4(-0.7373937, 0.6754632, 0.037, -4.0));
const float MOUTH_STIRRED = 0.18, MOUTH_CLOCK = 6.2831853 / 1024.0;

// Where the water at `at` lay before it was stirred. Each band slides along itself, so nothing folds over.
vec2 WaterMouthStirred(WaterMouth mouth, vec2 at, float seconds) {
	vec2 coast = mouth.Points[MOUTH_COAST].xy, way = normalize(mouth.Points[MOUTH_COAST + 1].xy - coast);
	float plume = mouth.More.x, grows = smoothstep(0.0, 0.2, dot(at - coast, way) / plume);
	if (grows <= 0.0) return at;
	for (int index = 0; index < 6; index++) {
		vec4 stir = MOUTH_STIRS[index];
		float wide = stir.z * plume;
		at += vec2(-stir.y, stir.x) * (grows * MOUTH_STIRRED * wide *
			sin(6.2831853 / wide * dot(at, stir.xy) + MOUTH_CLOCK * stir.w * seconds + 6.2831853 * mouth.More.z * (stir.w + 5.0)));
	}
	return at;
}

// How much of the waves is left near the crossing, from `covered` by the river itself.
float WaterMouthWaves(WaterMouth mouth, vec2 at, float covered) {
	return mix(1.0, smoothstep(0.2 * mouth.Axis.z, mouth.Axis.z, length(at)) * (1.0 - covered), mouth.More.y);
}

// @param at Metres from the mouth, over its axes.
WaterMouths WaterMouthAt(WaterMouth mouth, vec2 at, float seconds) {
	vec2 stirred = WaterMouthStirred(mouth, at, seconds);
	float covered = 0.0, sum = 0.0, onward = 0.0;
	WaterMouths found = NO_MOUTHS;
	found.Silt = mouth.Place.w;
	for (int part = 0; part + 1 < MOUTH_POINTS; part++) {
		vec4 a = mouth.Points[part], b = mouth.Points[part + 1];
		vec2 way = b.xy - a.xy, off = stirred - a.xy;
		float square = max(dot(way, way), 1e-4), along = clamp(dot(off, way) / square, 0.0, 1.0);
		float inside = 1.0 - smoothstep(0.45, 1.0, length(off - way * along) / mix(a.z, b.z, along));
		if (inside <= 0.0) continue;
		float own = mix(a.w, b.w, along) * inside;
		found.Own = max(found.Own, own);
		if (part < MOUTH_CROSSING) {
			covered = max(covered, inside);
			continue;
		}
		sum += own;
		found.Flow += way * (own * own / sqrt(square));
		onward += own * (part < MOUTH_COAST ? (float(part - MOUTH_CROSSING) + along) / float(MOUTH_COAST - MOUTH_CROSSING) : 1.0);
	}
	found.Covered = covered;
	found.Waves = WaterMouthWaves(mouth, at, covered);
	if (sum > 0.0) {
		found.Flow *= mouth.Axis.w / sum;
		found.Out = onward / sum * (1.0 - covered);
	}
	if (mouth.More.w > 0.0) {
		// Thinner from there on, and furthest in the middle.
		float half_ = mouth.Points[MOUTH_CROSSING].z, on = (max(at.x, 0.0) + 0.4 * abs(at.y)) / (12.0 + 1.6 * half_);
		found.Foam = vec4(at, 1.2 * half_, mouth.More.w * exp(-2.2 * on) * (1.0 - smoothstep(0.5, 1.0, on)));
	}
	return found;
}

// All of the view at once.
//
// @param rest In the pattern of ripples and foam.
WaterMouths WaterMouthsAt(vec2 rest, float seconds) {
	WaterMouths all = NO_MOUTHS;
	int count = int(rows.Rows.MouthLook.w);
	float none = 1.0, weighs = 0.0, onward = 0.0;
	for (int index = 0; index < count; index++) {
		vec4 place = rows.Rows.Mouths[index].Place;
		vec2 off = rest - place.xy;
		if (dot(off, off) >= place.z * place.z) continue;
		WaterMouth mouth = rows.Rows.Mouths[index];
		vec2 axis = mouth.Axis.xy;
		WaterMouths here = WaterMouthAt(mouth, vec2(dot(off, axis), dot(off, vec2(-axis.y, axis.x))), seconds);
		here.Own *= mouth.More.y;
		all.Waves = min(all.Waves, here.Waves);
		if (here.Foam.w > all.Foam.w) all.Foam = here.Foam;
		none *= 1.0 - here.Own;
		// Where one covers the water, what others bring there counts for nothing.
		float over = 1.0 + 30.0 * here.Covered, weight = here.Own * over * over;
		weighs += weight;
		onward += weight * here.Out;
		all.Silt += weight * here.Silt;
		all.Flow += weight * mouth.More.y * (axis * here.Flow.x + vec2(-axis.y, axis.x) * here.Flow.y);
	}
	if (weighs > 0.0) {
		all.Own = 1.0 - none;
		all.Silt /= weighs;
		all.Flow /= weighs;
		all.Out = onward / weighs;
	}
	return all;
}

// The share of the waves alone, for vertices. The part of a course up the river is never stirred.
float WaterMouthsCalm(vec2 rest) {
	int count = int(rows.Rows.MouthLook.w);
	float waves = 1.0;
	for (int index = 0; index < count; index++) {
		vec4 place = rows.Rows.Mouths[index].Place;
		vec2 off = rest - place.xy;
		if (dot(off, off) >= place.z * place.z) continue;
		WaterMouth mouth = rows.Rows.Mouths[index];
		vec2 axis = mouth.Axis.xy, at = vec2(dot(off, axis), dot(off, vec2(-axis.y, axis.x)));
		float covered = 0.0;
		for (int part = 0; part < MOUTH_CROSSING; part++) {
			vec4 a = mouth.Points[part], b = mouth.Points[part + 1];
			vec2 way = b.xy - a.xy, from = at - a.xy;
			float along = clamp(dot(from, way) / max(dot(way, way), 1e-4), 0.0, 1.0);
			covered = max(covered, 1.0 - smoothstep(0.45, 1.0, length(from - way * along) / mix(a.z, b.z, along)));
		}
		waves = min(waves, WaterMouthWaves(mouth, at, covered));
	}
	return waves;
}

// Gives water that looks as `row` says the look of a river that owns so much of it: that of the river at
// 1. `render::AddMouth` does the same.
void WaterMouthLook(inout WaterBodyRow row, float own, float silt) {
	vec4 colour = mix(row.Colour, rows.Rows.MouthColour, own);
	float held = silt * own;
	row.Colour = vec4(SiltColour(colour.rgb, held),
		SiltDensity(colour.a, held) + colour.a * (1.0 - own) * (1.0 - SiltClears(held)));
	// Where little of it is left in deep water that is green and milky, and not a thin brown.
	float thin = smoothstep(0.0, 0.1, held) * (1.0 - smoothstep(0.2, 0.7, held)) * (1.0 - own);
	row.Colour.rgb = mix(row.Colour.rgb, MOUTH_THIN, thin);
	row.Absorption.rgb = mix(row.Absorption.rgb, rows.Rows.MouthAbsorption.rgb, own) + SILT_TAKES * held;
	row.Look.xyz = mix(row.Look.xyz, rows.Rows.MouthLook.xyz, own);
	row.Drying.w *= 1.0 - smoothstep(0.08, 0.35, held);
}

#endif
