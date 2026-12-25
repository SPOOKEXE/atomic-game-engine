// Foam as it lies on water: a net of white strings that thins until its holes meet.
//
// Before this, include engine-noise.glsl and rain-common.glsl.

#ifndef WATER_LACE_GLSL
#define WATER_LACE_GLSL

// How far `place` is from the strings between bubbles a metre wide: 0 on one, and up to
// about 1 in the middle of a hole.
float WaterFoamHole(vec2 place, uint salt) {
	vec2 cell = floor(place), part = place - cell;
	float first = 8.0, second = 8.0;
	for (int row = -1; row <= 1; row++)
		for (int column = -1; column <= 1; column++) {
			vec2 beside = vec2(column, row);
			vec2 middle = RainHash(cell + beside, salt).xy * 0.86 + 0.07;
			float away = length(beside + middle - part);
			second = min(second, max(first, away));
			first = min(first, away);
		}
	return second - first;
}

// Metres across the large holes and the small ones between them.
const float LACE_HOLE = 0.28, LACE_FINE = 0.11;

// How white the water is at `place`, 0 to 1, where `cover` of it is under foam.
//
// @param place Metres that move with the water, so that the net does.
// @param footprint Metres of the surface under one pixel.
float WaterLace(vec2 place, float cover, float footprint) {
	if (cover <= 0.01) return 0.0;
	// What a pixel cannot show is as white as it is on the whole.
	float whole = cover * cover * 0.8, far = smoothstep(0.3, 1.0, footprint / LACE_HOLE);
	if (far >= 1.0) return whole;
	// Never one size, and thicker here than there.
	vec2 bent = place + (vec2(LookNoise(vec3(place * 3.1, 3.0)), LookNoise(vec3(place * 3.1, 11.0))) - 0.5) * 0.3;
	bent += (vec2(LookNoise(vec3(place * 11.0, 23.0)), LookNoise(vec3(place * 11.0, 29.0))) - 0.5) * 0.07;
	float patchy = LookNoise(vec3(place * 0.8, 7.0)) + 0.5 * LookNoise(vec3(place * 2.9, 5.0)) - 0.75;
	float full = clamp(cover + 0.9 * patchy * (1.0 - cover) * smoothstep(0.0, 0.3, cover), 0.0, 1.0);
	float soft = 0.07 + 0.8 * footprint / LACE_HOLE, softer = 0.12 + 0.8 * footprint / LACE_FINE;
	// The strings of the large holes last longest, those of the small ones go first.
	float wide = full * full * 1.1, thin = max(full - 0.25, 0.0);
	thin *= thin * 1.5;
	// A string is thick in one place and torn in the next.
	wide *= 0.35 + 1.3 * LookNoise(vec3(place * 6.0, 13.0));
	float strings = 1.0 - smoothstep(wide * 0.3 - soft, wide + soft, WaterFoamHole(bent / LACE_HOLE, 0x4C414345u));
	float fine = 1.0 - smoothstep(thin * 0.3 - softer, thin + softer, WaterFoamHole(bent / LACE_FINE, 0x46494E45u));
	float net = max(strings * smoothstep(0.02, 0.35, full), fine * smoothstep(0.25, 0.6, full));
	// Bubbles make even the thick of it uneven.
	net *= 0.72 + 0.28 * mix(LookNoise(vec3(place * 31.0, 2.0)), 1.0, max(full * full, smoothstep(0.01, 0.05, footprint)));
	return mix(net, whole, far);
}

#endif
