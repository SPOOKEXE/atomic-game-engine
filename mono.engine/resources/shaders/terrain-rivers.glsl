// The rivers and ponds of smooth ground too far off for real water, painted on it.
//
// Include with TERRAIN_RIVERS a storage buffer binding of the fragment stage. The table
// is `PackTerrainRivers`'s.
layout(set = 2, binding = TERRAIN_RIVERS, std430) readonly buffer TerrainRiverTable {
	uint Words[];
} terrainRivers;

#include "river-switch.glsl"
#include "river-silt.glsl"

// `RIVER_LAND`, `SQUARE_METRES` and `SQUARES_ACROSS` of `RiverNetwork`.
const float RIVER_LAND = 75008.0;
const float RIVER_SQUARE = 128.0;
const int RIVER_SQUARES = 1172;
// `RIVERS_BESIDE`, for the rivers of round ground.
const float RIVER_BESIDE = 192.0;
// The middle of `NarrowingAt`, whose bays are too small to see from here.
const float RIVER_NARROWING = 0.84;
const uint RIVER_POND = 0x80000000u;

vec4 RiverRow(uint first, uint row) {
	uint at = first + row * 4u;
	return uintBitsToFloat(
		uvec4(terrainRivers.Words[at], terrainRivers.Words[at + 1u], terrainRivers.Words[at + 2u], terrainRivers.Words[at + 3u])
	);
}

// What the water takes of a pixel: x its share, y how deep it is, z how white, w its silt.
//
// @param at     Metres from the world's zero.
// @param atX    What that changes by to the next pixel along each side of the picture.
// @param firsts The first entry and the first row of the table.
// @param place  The same place from the eye, and `perMetre` as `RiverSwitch` takes them.
// @param widest Metres across a pixel from which on it holds more water than its one square knows of.
vec4 TerrainRiverAt(vec2 at, vec2 atX, vec2 atY, uvec2 firsts, vec3 place, float perMetre, float widest) {
	vec4 found = vec4(0.0);
	// The square under its middle. That one lists the water near it with all of its banks, so
	// a pixel that reaches into the next misses slivers at the most.
	ivec2 square = ivec2(floor((at + RIVER_LAND) / RIVER_SQUARE));
	if (any(lessThan(square, ivec2(0))) || any(greaterThanEqual(square, ivec2(RIVER_SQUARES)))) return found;
	uint first = uint(square.y * RIVER_SQUARES + square.x);
	for (uint entry = terrainRivers.Words[first], end = terrainRivers.Words[first + 1u]; entry < end; ++entry) {
		uint row = terrainRivers.Words[firsts.x + entry];
		// The way out of the water, how far along it the pixel is, and half the width there.
		vec2 out_;
		float away, half_, width_, depth, white = 0.0, silt = 0.0;
		if ((row & RIVER_POND) != 0u) {
			row &= ~RIVER_POND;
			vec4 pond = RiverRow(firsts.y, row), more = RiverRow(firsts.y, row + 1u);
			vec2 off = at - pond.xy;
			vec2 turned = vec2(dot(off, more.xy), dot(off, vec2(-more.y, more.x)));
			float round_ = max(length(turned / pond.zw), 1e-3);
			// As if it were round, with the pixel as far out as it is of the real shape.
			away = length(off);
			half_ = away / round_ * RIVER_NARROWING;
			width_ = 2.0 * min(pond.z, pond.w);
			out_ = off / max(away, 1e-3);
			depth = unpackHalf2x16(floatBitsToUint(more.w)).x;
		} else {
			vec4 from = RiverRow(firsts.y, row), to = RiverRow(firsts.y, row + 1u);
			vec2 way = to.xy - from.xy, off = at - from.xy;
			float along = clamp(dot(off, way) / max(dot(way, way), 1e-3), 0.0, 1.0);
			off -= way * along;
			away = length(off);
			width_ = 2.0 * mix(from.z, to.z, along);
			half_ = 0.5 * width_ * RIVER_NARROWING;
			// In the very middle the way out is across the stream.
			out_ = away > 1e-2 ? off / away : normalize(vec2(-way.y, way.x));
			vec2 packed_ = unpackHalf2x16(floatBitsToUint(from.w));
			depth = packed_.x;
			float steps = floor(packed_.y * 0.5);
			white = packed_.y - 2.0 * steps;
			silt = steps / 15.0;
		}
		// How far the pixel reaches that way, and what of it lies between the banks.
		float width = max(abs(dot(out_, atX)) + abs(dot(out_, atY)), 0.05);
		float share = max(min(away + width * 0.5, half_) - max(away - width * 0.5, -half_), 0.0) / width;
		share *= RiverSwitch(width_, place, perMetre).x;
		share *= 1.0 - smoothstep(widest * 0.5, widest, width);
		if (share > found.x) found = vec4(share, depth, white, silt);
	}
	return found;
}
