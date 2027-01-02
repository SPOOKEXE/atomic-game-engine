// Waves too short for the pixels they lie in, as they show from low down.
//
// Seen flat, one row of pixels covers many crests, one behind the other. A wave there can be
// drawn neither as a shape nor by its mean, which is a sea of glass: what the eye has are the
// crests that stand before the rest, short streaks as wide as a crest, a row or two high, with
// a white one here and there. They are drawn as that, in cells of the view: rows of a few
// pixels, and in each of them steps as long as crests are at that distance.

#ifndef WATER_FAR_GLSL
#define WATER_FAR_GLSL

#include "water-micro-normal.glsl"

// Metres of water a pixel covers away from the eye from which on its waves show as streaks, and
// those at which nothing else of them is left.
const float FAR_FROM = 0.7, FAR_WHOLE = 3.0;
// Pixels a streak is high, and one with foam on it.
const float FAR_ROW = 2.1, FAR_WHITE_ROW = 1.9;
// Seconds a crest stands before another one does. The clock holds a whole number of them.
const float FAR_SECONDS = 4.0, FAR_WHITE_SECONDS = 8.0;

struct WaterFarSea {
	// How much of the waves there shows as streaks, 0 to 1.
	float Share;
	// The way the surface leans toward the eye in them, in deviations: 0 on the whole.
	float Lean;
	// The share of the pixel under white crests.
	float White;
};

// @param from From the eye to the water, in metres.
// @param pixel Metres a pixel is wide a metre from the eye.
// @param crest Metres its crests are long.
// @param white The share of the sea that is white.
WaterFarSea WaterFar(vec3 from, float pixel, float crest, float white, float seconds) {
	WaterFarSea sea = WaterFarSea(0.0, 0.0, 0.0);
	float away = length(from.xz), high = abs(from.y);
	if (away < 1.0 || high < 0.01) return sea;
	sea.Share = smoothstep(FAR_FROM, FAR_WHOLE, away * away * pixel / high);
	if (sea.Share <= 0.0) return sea;
	// Pixels under the horizon, and the way round.
	float under = high / (away * pixel), round_ = atan(from.z, from.x);
	// Streaks shorter than some pixels would be grain, so further off it is whole groups of them.
	float wide = max(0.6 * crest / away, 5.0 * pixel), level = log2(wide), whole = floor(level);
	for (int layer = 0; layer < 2; layer++) {
		float turns = seconds / FAR_SECONDS + 0.5 * float(layer), age = fract(turns);
		uint salt = uint(int(floor(turns)) % int(1024.0 / FAR_SECONDS)) * 2u + uint(layer) + 4096u;
		// Turned a little, each its own way, or the squares of the noise would show.
		vec2 at = vec2(round_ * exp2(-whole), under / FAR_ROW);
		vec2 slant = vec2(at.x + 0.35 * at.y, at.y - 0.3 * at.x), other = vec2(0.5 * at.x - 0.4 * at.y, at.y + 0.2 * at.x) + 37.0;
		vec4 shorter = RippleNoise(slant, salt), longer = RippleNoise(other, salt);
		// 4.4 would make the spread of two such fields one. Each pixel still holds more than one
		// wave, which even out.
		vec2 two = mix(shorter.xy, longer.xy, level - whole) - 0.5;
		sea.Lean += (two.x + 0.6 * two.y) * 2.4 * sqrt(1.0 - abs(2.0 * age - 1.0));
	}
	if (white <= 0.0) return sea;
	// Rows of white crests, each in a cell of its own that it does not fill.
	for (int beside = 0; beside < 2; beside++) {
		// Every second set of rows lies between the first.
		float at = under / FAR_WHITE_ROW + 0.5 * float(beside);
		float row = floor(at);
		float here = high / (max(row + 0.5 - 0.5 * float(beside), 0.25) * FAR_WHITE_ROW * pixel);
		float cell = max(1.3 * crest / here, 9.0 * pixel);
		vec4 begins = RainHash(vec2(row, 7.0), 5120u + uint(beside));
		float along = round_ / cell + begins.x * 64.0, number = floor(along);
		float turns = seconds / FAR_WHITE_SECONDS + RainHash(vec2(number, row), 5122u + uint(beside)).x;
		int counted = int(floor(turns)) % int(1024.0 / FAR_WHITE_SECONDS);
		vec4 luck = RainHash(vec2(number, row), 6144u + uint(counted) * 2u + uint(beside));
		// From low down crests hide the water behind them, so there is more white to be seen than
		// the sea has.
		if (luck.x > mix(4.0, 1.0, min(8.0 * high / away, 1.0)) * white) continue;
		float half_ = mix(0.07, 0.42, luck.y * luck.y * luck.y), side = (along - number - mix(half_, 1.0 - half_, luck.z)) / half_;
		// Thick at one end and torn into threads at the other.
		vec4 torn = RippleNoise(vec2(along * 13.0, at * 3.0) + luck.xy * 512.0, 5124u);
		float off = length(vec2(side, (fract(at) - 0.5) * 2.0 + 0.7 * (torn.x - 0.5)));
		float body_ = 1.0 - smoothstep(0.2, 1.0, off + 0.9 * (torn.y - 0.35) * smoothstep(-0.6, 0.8, luck.w < 0.5 ? side : -side));
		// It comes at once and goes slowly.
		float age = fract(turns), lasts = smoothstep(0.0, 0.1, age) * (1.0 - smoothstep(0.2, 1.0, age));
		sea.White = max(sea.White, body_ * lasts * mix(0.12, 1.0, luck.w * luck.w));
	}
	sea.White *= sea.Share;
	return sea;
}

#endif
