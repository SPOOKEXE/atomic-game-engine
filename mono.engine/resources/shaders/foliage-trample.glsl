// Ways that were trodden through the plants and rise again, from the cells of
// `render/src/foliage/TrampleWindow.hpp`. Include it after `Frame` of `foliage-plant.glsl`.
//
// A cell keeps its last press and the one before with their times. How far each has risen
// follows from the clock alone, and the last one arrives over the one before, so what
// presses a place again bends it from where it is.
layout(set = 0, binding = 5, std430) readonly buffer Trampled { uvec4 cells[]; } trampled;

const float TRAMPLE_CELL = 0.25;
const int TRAMPLE_TILE = 16;
const int TRAMPLE_TILES = 64;
const float TRAMPLE_HEIGHTS = 1024.0;
const float TRAMPLE_CLOCK = 128.0;
// Seconds in which a press arrives. Whoever pressed still stands near for longer.
const float TRAMPLE_ARRIVES = 0.35;
// `scene::TRAMPLE_STANDS` and `scene::TRAMPLE_WORN`.
const float TRAMPLE_STANDS = 0.35;
const float TRAMPLE_WORN = 3.0;
// Metres from the eye between which trails end, inside the window's 128 less a tile.
const float TRAMPLE_FADES = 108.0;
const float TRAMPLE_ENDS = 122.0;
// How hard a way is pressed that nobody walked again.
const float TRAMPLE_ONCE = 0.82;

// Which way a plant lies and how far over, then how flat it is pressed, all 0 to 1.
struct FoliageTrail {
	vec2 Push;
	float Crush;
};

// What is left of one press, in the space of `FoliageTrail`, and how far it has arrived.
//
// @param base   The height of the plant's root, wrapped as the cells are.
// @param height Metres the plant stands up.
// @param clock  `Trail.x` of the frame it is asked for.
vec4 TramplePress(uvec2 press, float base, float height, float clock, float seconds) {
	if (press.y == 0u) return vec4(0.0);
	float level = float((press.y & 15u) << 8u | press.x >> 24u) * TRAMPLE_CELL;
	float above = mod(level - base + 0.5 * TRAMPLE_HEIGHTS, TRAMPLE_HEIGHTS) - 0.5 * TRAMPLE_HEIGHTS;
	// Another floor's.
	float touch = (1.0 - smoothstep(height, height + 0.5, above)) * smoothstep(-1.75, -1.0, above);
	float age = float(int((uint(clock) - (press.y >> 8u)) << 8u) >> 8) / TRAMPLE_CLOCK;
	float worn = float(press.y >> 4u & 15u) / 15.0;
	float lasts = seconds * (1.0 + (TRAMPLE_WORN - 1.0) * worn);
	float left = touch * mix(TRAMPLE_ONCE, 1.0, worn) * (1.0 - smoothstep(TRAMPLE_STANDS * lasts, lasts, age));
	return vec4(
		unpackSnorm4x8(press.x).xy * left, unpackUnorm4x8(press.x).z * left,
		touch * smoothstep(0.0, TRAMPLE_ARRIVES, age)
	);
}

vec3 TrampleCell(ivec2 at, float base, float height, float clock, float seconds) {
	ivec2 cell = at & (TRAMPLE_TILE * TRAMPLE_TILES - 1);
	ivec2 tile = cell / TRAMPLE_TILE;
	uint row = uint(tile.y * TRAMPLE_TILES + tile.x);
	uint page = trampled.cells[row >> 2u][row & 3u];
	if (page == 0u) return vec3(0.0);
	cell &= TRAMPLE_TILE - 1;
	uvec4 kept = trampled.cells[page * uint(TRAMPLE_TILE * TRAMPLE_TILE) + uint(cell.y * TRAMPLE_TILE + cell.x)];
	vec4 last = TramplePress(kept.xy, base, height, clock, seconds);
	return mix(TramplePress(kept.zw, base, height, clock, seconds).xyz, last.xyz, last.w);
}

// @param at     Where on the ground, relative to the world's origin.
// @param root   Of the plant.
// @param differ Four numbers from 0 to 1 that are the plant's own.
// @param whole  Whether the plant bends as one. Otherwise cells run into each other.
FoliageTrail FoliageTrailAt(
	FoliageSpecies kind, vec2 at, vec3 root, float height, vec4 differ, float clock, bool whole
) {
	FoliageTrail trail = FoliageTrail(vec2(0.0), 0.0);
	float seconds = uintBitsToFloat(kind.Levels.w);
	if (frame.Trail.w <= 0.0 || seconds <= 0.0) return trail;
	float near = 1.0 - smoothstep(TRAMPLE_FADES, TRAMPLE_ENDS, distance(root.xz, frame.Trail.yz));
	if (near <= 0.0) return trail;
	// Some stand up again sooner than others.
	seconds *= mix(0.75, 1.0, differ.x);
	float base = root.y + frame.TrailFrom.y;
	vec2 place = (at + frame.TrailFrom.xz) / TRAMPLE_CELL;
	vec3 found;
	if (whole) {
		// Neighbours read about where they stand and not one square each.
		found = TrampleCell(ivec2(floor(place + differ.yz - 0.5)), base, height, clock, seconds);
	} else {
		place -= 0.5;
		ivec2 low = ivec2(floor(place));
		vec2 share = place - vec2(low);
		found = mix(
			mix(TrampleCell(low, base, height, clock, seconds),
				TrampleCell(low + ivec2(1, 0), base, height, clock, seconds), share.x),
			mix(TrampleCell(low + ivec2(0, 1), base, height, clock, seconds),
				TrampleCell(low + ivec2(1, 1), base, height, clock, seconds), share.x),
			share.y
		);
	}
	// No two lie quite the same way, or quite as flat.
	float turn = 0.7 * (differ.w - 0.5);
	float even = mix(0.8, 1.0, differ.y) * near;
	trail.Push = mat2(cos(turn), sin(turn), -sin(turn), cos(turn)) * found.xy * even;
	trail.Crush = found.z * even;
	return trail;
}
