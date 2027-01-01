// The water of rivers in the sea or the lake they end in: how much of what is at a place came down a
// river, the earth in it, its current, and how far the waves there have died down.
//
// The twin of `water::MouthWaterOf`, which says what the numbers mean.
//
// Before this, include water-round-rows.glsl and declare the block `rows` with `WaterRoundRows` in it. Define
// WATER_MOUTHS_LEAVE where a river may run out of the lake. Water without one is cheaper.
#ifndef WATER_MOUTH_GLSL
#define WATER_MOUTH_GLSL

#include "river-silt.glsl"

// The light that the last of a plume sends back, and one with little earth in it: milky, for it lies over pale ground.
const vec3 MOUTH_THIN = vec3(0.028, 0.092, 0.082), MOUTH_MILKY = vec3(0.062, 0.108, 0.078);

struct WaterMouths {
	float Own, Silt, Waves, Out;
	vec2 Flow;
	// The foam of a steep river: xy where it lies in its pattern, z how much is left, 0 to 1.
	vec3 Foam;
	// How much of a lake has ended here, and whether a river that runs out of it lies over it.
	float Gone;
	bool Under;
};
const WaterMouths NO_MOUTHS = WaterMouths(0.0, 0.0, 1.0, 1.0, vec2(0.0), vec3(0.0), 0.0, false);

// How the sea stirs a plume: x and y the way a band of it goes, z how wide that is in lengths of the
// plume, w how often it comes by in the time after which the clock of the water starts over.
const vec4 MOUTH_STIRS[6] = vec4[6](
	vec4(0.8829476, 0.4694716, 0.62, 1.0), vec4(-0.2272021, 0.9738476, 0.37, -1.0),
	vec4(0.6216100, -0.7833269, 0.21, 2.0), vec4(0.9950042, 0.0998334, 0.118, -2.0),
	vec4(0.3623578, 0.9320391, 0.066, 3.0), vec4(-0.7373937, 0.6754632, 0.037, -4.0));
// A lake ends within so many widths beside a river that runs out of it. Past that it may have another bay.
const float MOUTH_VALLEY = 5.0;
const float MOUTH_STIRRED = 0.18, MOUTH_TIME = 1024.0, MOUTH_CLOCK = 6.2831853 / MOUTH_TIME;

// Its rows are read where they are asked for. A device keeps a whole mouth in slow memory.
#define WATER_MOUTH(mouth) rows.Rows.Mouths[mouth]

// Where the water at `at` lay before it was stirred. Each band slides along itself, so nothing folds over.
vec2 WaterMouthStirred(int mouth, vec2 at, float seconds) {
	vec2 coast = WATER_MOUTH(mouth).Points[MOUTH_COAST].xy, way = normalize(WATER_MOUTH(mouth).Points[MOUTH_COAST + 1].xy - coast);
	float plume = WATER_MOUTH(mouth).More.x, luck = WATER_MOUTH(mouth).More.w < 0.0 ? 0.0 : 6.2831853 * WATER_MOUTH(mouth).More.z, grows = smoothstep(0.0, 0.2, dot(at - coast, way) / plume);
	if (grows <= 0.0) return at;
	for (int index = 0; index < 6; index++) {
		vec4 stir = MOUTH_STIRS[index];
		float wide = stir.z * plume;
		at += vec2(-stir.y, stir.x) * (grows * MOUTH_STIRRED * wide *
			sin(6.2831853 / wide * dot(at, stir.xy) + MOUTH_CLOCK * stir.w * seconds + luck * (stir.w + 5.0)));
	}
	return at;
}

// How much of the waves is left near the crossing, from `covered` by the river itself.
float WaterMouthWaves(int mouth, vec2 at, float covered) {
	float calms = WATER_MOUTH(mouth).Axis.z;
	return mix(1.0, smoothstep(0.2 * calms, calms, length(at)) * (1.0 - covered), WATER_MOUTH(mouth).More.y);
}

// @param at Metres from the mouth, over its axes.
WaterMouths WaterMouthAt(int mouth, vec2 at, float seconds) {
	vec2 stirred = WaterMouthStirred(mouth, at, seconds);
	float covered = 0.0, sum = 0.0, onward = 0.0;
	WaterMouths found = NO_MOUTHS;
	found.Silt = WATER_MOUTH(mouth).Place.w;
	vec4 b = WATER_MOUTH(mouth).Points[0];
	for (int part = 0; part + 1 < MOUTH_POINTS; part++) {
		vec4 a = b;
		b = WATER_MOUTH(mouth).Points[part + 1];
		vec2 way = b.xy - a.xy, off = stirred - a.xy;
		float square = max(dot(way, way), 1e-4), along = clamp(dot(off, way) / square, 0.0, 1.0);
		// Out at sea it has no banks, and thins out all the way from its middle.
		float even = part < MOUTH_COAST ? 0.45 : part == MOUTH_COAST ? mix(0.45, 0.1, along) : 0.1;
		float inside = 1.0 - smoothstep(even, 1.0, length(off - way * along) / mix(a.z, b.z, along));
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
	found.Waves = WaterMouthWaves(mouth, at, covered);
	if (sum > 0.0) {
		found.Flow *= WATER_MOUTH(mouth).Axis.w / sum;
		found.Out = onward / sum * (1.0 - covered);
	}
	float half_ = WATER_MOUTH(mouth).Points[MOUTH_CROSSING].z, aside = abs(at.y), rapids = WATER_MOUTH(mouth).More.w;
	if (rapids > 0.0) {
		// As white as the river at first, or that would end in a line. Thinner from there on, and furthest in the middle.
		float on = (max(at.x, 0.0) + 0.4 * aside) / (12.0 + 1.6 * half_);
		// It spreads on its way and ends in tongues.
		on *= 1.0 + 0.2 * sin(0.31 * at.y + 0.17 * at.x + 1.0) + 0.12 * sin(0.67 * at.y - 0.11 * at.x) + 0.05 * sin(1.13 * at.y + 0.43 * at.x);
		float left = min(1.6 * rapids, 1.0) * exp(-2.2 * on) * (1.0 - smoothstep(0.1, 1.15, on)) *
					 (1.0 - smoothstep(0.35, 0.7, aside / (half_ * (1.0 + 0.9 * on))));
		// It fades where the clock of the water starts over, for its pattern jumps there.
		found.Foam = vec3(at.y, 0.7 * (at.x - WATER_MOUTH(mouth).Axis.w * seconds),
			left * smoothstep(0.0, 2.0, seconds) * (1.0 - smoothstep(MOUTH_TIME - 2.0, MOUTH_TIME, seconds)));
	}
#ifdef WATER_MOUTHS_LEAVE
	if (rapids < 0.0) {
		// The picture of where a lake is has places hundreds of metres wide, and goes on over the river.
		float left = at.x / rapids;
		found.Under = left > 0.0 && left < 1.7;
		found.Gone = smoothstep(1.3, 1.6, left) * step(aside, MOUTH_VALLEY * half_);
	}
#endif
	return found;
}

#ifdef WATER_MOUTHS_LEAVE
// The end of a lake bends down along the river that runs out of it, or one would look under its edge
// from down there.
//
// @param rest    Where sight meets its level, in the pattern of ripples and foam.
// @param onward  The way there from the eye, over the ground.
// @param high    Metres the eye stands over that level.
// @return        How much further sight goes until it meets the bent water, in lengths of that way, or
//                below zero where it never does.
float WaterMouthsBend(vec2 rest, vec2 onward, float high) {
	int count = int(rows.Rows.MouthLook.w);
	for (int index = 0; index < count && high > 0.0; index++) {
		vec4 more = rows.Rows.Mouths[index].More, place = rows.Rows.Mouths[index].Place;
		vec2 off = rest - place.xy;
		if (more.w >= 0.0 || dot(off, off) >= place.z * place.z) continue;
		vec2 down = -rows.Rows.Mouths[index].Axis.xy;
		float left = dot(off, down);
		if (left <= 0.0 || abs(off.x * down.y - off.y * down.x) > MOUTH_VALLEY * rows.Rows.Mouths[index].Points[MOUTH_CROSSING].z) continue;
		float nearer = high - more.z * dot(onward, down);
		return nearer > 0.0 ? more.z * left / nearer : -1.0;
	}
	return 0.0;
}
#endif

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
		vec2 axis = rows.Rows.Mouths[index].Axis.xy;
		WaterMouths here = WaterMouthAt(index, vec2(dot(off, axis), dot(off, vec2(-axis.y, axis.x))), seconds);
		float shows = rows.Rows.Mouths[index].More.y;
		here.Own *= shows;
		all.Waves = min(all.Waves, here.Waves);
		if (here.Foam.z > all.Foam.z) all.Foam = here.Foam;
		all.Gone = max(all.Gone, here.Gone * shows);
		all.Under = all.Under || here.Under;
		none *= 1.0 - here.Own;
		// Where all of the water is one's own, what others bring there counts for nothing.
		float weight = here.Own / (1.01 - here.Own);
		weighs += weight;
		onward += weight * here.Out;
		all.Silt += weight * here.Silt;
		all.Flow += weight * shows * (axis * here.Flow.x + vec2(-axis.y, axis.x) * here.Flow.y);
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
		vec2 axis = rows.Rows.Mouths[index].Axis.xy, at = vec2(dot(off, axis), dot(off, vec2(-axis.y, axis.x)));
		float covered = 0.0;
		for (int part = 0; part < MOUTH_CROSSING; part++) {
			vec4 a = rows.Rows.Mouths[index].Points[part], b = rows.Rows.Mouths[index].Points[part + 1];
			vec2 way = b.xy - a.xy, from = at - a.xy;
			float along = clamp(dot(from, way) / max(dot(way, way), 1e-4), 0.0, 1.0);
			covered = max(covered, 1.0 - smoothstep(0.45, 1.0, length(from - way * along) / mix(a.z, b.z, along)));
		}
		waves = min(waves, WaterMouthWaves(index, at, covered));
	}
	return waves;
}

// Gives water that looks as `row` says the look of a river that owns so much of it: that of the river at
// 1. `render::AddMouth` does the same.
//
// @param out_ `WaterMouths::Out`.
void WaterMouthLook(inout WaterBodyRow row, float own, float silt, float out_) {
	vec4 colour = mix(row.Colour, rows.Rows.MouthColour, own);
	float held = silt * own;
	row.Colour = vec4(SiltColour(colour.rgb, held),
		SiltDensity(colour.a, held) + colour.a * (1.0 - own) * (1.0 - SiltClears(held)));
	// Where little of it is left in deep water that is green and milky, and not a thin brown.
	float thin = smoothstep(0.0, 0.3, held) * (1.0 - smoothstep(0.2, 0.7, held)) * (1.0 - own);
	float milky = smoothstep(0.0, 0.15, held) * (1.0 - smoothstep(0.3, 0.6, silt)) * out_;
	row.Colour.rgb = mix(mix(row.Colour.rgb, MOUTH_THIN, thin), MOUTH_MILKY, milky);
	row.Absorption.rgb = mix(row.Absorption.rgb, rows.Rows.MouthAbsorption.rgb, own) + SILT_TAKES * held;
	row.Look.xyz = mix(row.Look.xyz, rows.Rows.MouthLook.xyz, own);
	row.Drying.w *= 1.0 - smoothstep(0.08, 0.35, held);
}

#endif
