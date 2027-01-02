// Foam as it lies on water: a skin that tears, whose holes grow and run together until only
// strings and blots of it are left.

#ifndef WATER_LACE_GLSL
#define WATER_LACE_GLSL

#include "water-micro-normal.glsl"

// Metres from hole to hole: the wide ones, those in the walls between them, and bubbles.
const float LACE_WIDE = 0.46, LACE_FINE = 0.14, LACE_BUBBLE = 0.035;

// Holes about one metre apart round scattered points: in x how far `place` is from the wall
// between its hole and the next, 0 in the wall to 1 in the middle, and in y the luck of the hole.
vec2 LaceHoles(vec2 place, uint salt) {
	vec2 cell = floor(place), part = place - cell;
	float near = 8.0, next = 8.0, luck = 0.0;
	for (int index = 0; index < 9; index++) {
		vec2 at = vec2(index % 3 - 1, index / 3 - 1);
		vec4 seed = RainHash(cell + at, salt);
		vec2 off = at + 0.1 + 0.8 * seed.xy - part;
		float away = dot(off, off);
		if (away < near) {
			next = near;
			near = away;
			luck = seed.z;
		} else {
			next = min(next, away);
		}
	}
	near = sqrt(near);
	next = sqrt(next);
	return vec2((next - near) / (next + near), luck);
}

// How much of its foam a breaking wave leaves at `place`, in metres of the world. A crest breaks at
// some places before others, so what it leaves has rifts and no straight ends, and over a bar out in
// the bay whole stretches of it stay clear.
//
// @param ground Height of the bed over still water there, below zero under it.
float WaterSpillShare(vec2 place, float ground) {
	float patchy = RippleNoise(place * 0.13 + 7.0, 0x50415443u).x * 0.65 + RippleNoise(place * 0.41, 0x48455321u).x * 0.35;
	return mix(mix(0.42, 1.0, smoothstep(0.34, 0.6, patchy)), smoothstep(0.36, 0.7, patchy), smoothstep(0.25, 0.9, -ground));
}

// How much of the skin stands at a place `off` from the wall between two holes.
//
// @param wall How far a wall reaches into its holes: over 1 they are closed.
// @param soft How much of that a pixel blurs.
float LaceWall(float off, float wall, float soft) {
	return 1.0 - smoothstep(wall - soft, wall + soft, off);
}

// How white the water is at `place`, 0 to 1, where `cover` of it was put under foam. The
// foam thins with `cover`: at 1 there are a few holes, at a half about a third is white, and
// at a quarter a few torn strings are left.
//
// @param place Metres that move with the water, so that the net does.
// @param footprint Metres of the surface under one pixel.
// @param light The share of the light it sends back: foam is a heap of bubbles, brightest
// where it is thick, and grey in the dents and toward the edge of a hole.
float WaterLace(vec2 place, float cover, float footprint, out float light) {
	light = 1.0;
	if (cover <= 0.03) return 0.0;
	// What a pixel cannot show is as white as it is on the whole, and in patches as long as
	// it can show those.
	float patchy = mix(RippleNoise(place * 0.9, 0x4C414345u).x, 0.5, smoothstep(0.5, 2.0, footprint));
	float whole = 0.8 * smoothstep(0.1, 1.05, cover + 0.9 * (patchy - 0.5) * (1.0 - cover));
	float far = smoothstep(0.3, 1.0, footprint / LACE_WIDE);
	if (far >= 1.0) return whole;
	vec4 bends = RippleNoise(place * 2.3, 0x42454E44u), bent = RippleNoise(place * 7.0, 0x4C495454u);
	// The skin is drawn along as it tears, so no hole is quite round and no wall straight.
	vec2 at = place + (bends.xy - 0.5) * 0.34 + (bent.xy - 0.5) * 0.09;
	// It tears here sooner and there later, and in the end all of it is gone.
	float uneven = 0.6 * (patchy - 0.5) + 0.35 * (bends.z - 0.5) + 0.15 * (bent.z - 0.5);
	float stands = max(cover + uneven * min(2.2 * cover, 1.0), 0.0);
	// How far the walls reach. A hole differs from the next by how fast it grows, which counts for
	// nothing in the wall between them.
	float reach = 1.15 * stands * stands - 0.05;
	vec2 wide = LaceHoles(at / LACE_WIDE, 0x57494445u);
	wide.x *= 0.7 + 0.8 * wide.y;
	float blurred = 0.05 + footprint / LACE_WIDE;
	// A string thinner than a pixel covers less than one.
	float net = LaceWall(wide.x, reach, blurred) * smoothstep(0.0, blurred, reach);
	// How deep the skin is there, 0 at the edge of a hole.
	float deep = clamp(reach - wide.x, 0.0, 1.0);
	float fine = 1.0 - smoothstep(0.25, 0.8, footprint / LACE_FINE), bubbled = 1.0 - smoothstep(0.25, 0.8, footprint / LACE_BUBBLE);
	float heaped = 0.5;
	if (fine > 0.0 && net > 0.0) {
		vec2 holes = LaceHoles(vec2(0.8 * at.x - 0.6 * at.y, 0.6 * at.x + 0.8 * at.y) / LACE_FINE, 0x46494E45u);
		holes.x *= 0.5 + holes.y;
		float wall = 0.16 + 1.1 * deep + 0.35 * stands;
		net *= mix(1.0, LaceWall(holes.x, wall, 0.1 + footprint / LACE_FINE), fine);
		heaped = mix(0.5, 1.0 - smoothstep(0.0, 0.9, holes.x), fine);
	}
	float bubble = 0.5;
	if (bubbled > 0.0 && net > 0.0) {
		vec2 holes = LaceHoles(at / LACE_BUBBLE, 0x42554242u);
		net *= mix(1.0, LaceWall(holes.x, 0.3 + 2.0 * deep + 0.6 * holes.y, 0.2), 0.85 * bubbled);
		bubble = mix(0.5, 1.0 - holes.x * (0.4 + 0.6 * holes.y), bubbled);
	}
	// A thin skin is a single layer of bubbles, and one sees through it.
	net *= mix(0.55, 1.0, smoothstep(0.0, 0.35, deep));
	light = mix(0.3 + 0.2 * smoothstep(0.0, 0.7, deep) + 0.3 * heaped + 0.35 * (bubble - 0.35) + 0.25 * smoothstep(0.2, 0.8, bent.w), 0.8, far);
	return mix(net, whole, far);
}

float WaterLace(vec2 place, float cover, float footprint) {
	float light;
	return WaterLace(place, cover, footprint, light);
}

#endif
