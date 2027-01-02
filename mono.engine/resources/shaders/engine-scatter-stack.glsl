// The text of a stack of biomes as `ScatterTexels` packs it, and what it says of a place: which
// biomes lie there and where the seats of pieces are. `engine/scatter` asks it for each pixel and
// `scatter-points.glsl` once for each piece, so both see the same meadow.
#ifndef ENGINE_SCATTER_STACK
#define ENGINE_SCATTER_STACK

#include "engine-noise.glsl"

const int SCATTER_BIOME = 2, SCATTER_BIOME_TEXELS = 5, SCATTER_MOST_BIOMES = 12;
const int SCATTER_PIECE = SCATTER_BIOME + SCATTER_BIOME_TEXELS * SCATTER_MOST_BIOMES, SCATTER_PIECE_TEXELS = 10;
// How far the blades of a tuft drawn by itself fall, as a share of what they do in the slices.
const float SCATTER_POINT_LEAN = 0.45;
// `ShellShape`, `ShellNoise` and `ShellMix` of `scene/materials/ShellShapes.hpp`.
//@{
const int SHELL_SHAPE_TUFT = 0, SHELL_SHAPE_RING = 1, SHELL_SHAPE_BLOOM = 2, SHELL_SHAPE_CAP = 3,
		  SHELL_SHAPE_DOME = 4, SHELL_SHAPE_SCALE = 5,
		  SHELL_SHAPE_CUSTOM = 6, SHELL_SHAPE_BOX = 7, SHELL_SHAPE_STAR = 8, SHELL_SHAPE_HEART = 9,
		  SHELL_SHAPE_CRYSTAL = 10, SHELL_SHAPE_HOOP = 11;
const int SHELL_NOISE_SMOOTH = 0, SHELL_NOISE_RIDGES = 1, SHELL_NOISE_CELLS = 2, SHELL_NOISE_SPOTS = 3,
		  SHELL_NOISE_EVERYWHERE = 4;
const int SHELL_MIX_INSIDE = 0, SHELL_MIX_OUTSIDE = 1, SHELL_MIX_JOINED = 2;
//@}

// The noise of a biome, before its threshold. `BiomeNoiseAt` in ScatterStyle.cpp is the same.
// `corners` is 8.
float BiomeNoiseAt(vec4 noise, float warp, vec3 at, int corners) {
	int kind = int(noise.x);
	float sum = 0.0, all = 0.0, strength = 1.0, often = 1.0;
	// The first three steps are the pull that warps the rest.
	vec3 pull = vec3(0.0), from = at;
	bool cells = kind == SHELL_NOISE_CELLS || kind == SHELL_NOISE_SPOTS;
	for (int step_ = warp > 0.0 ? -3 : 0; step_ < (cells ? 0 : int(noise.z)); step_++) {
		bool first = step_ < 0;
		float value = LookNoise(first ? from * 0.9 + float(step_ * 36 + 119) : at * often + float(step_) * 19.0);
		if (first) {
			pull[step_ + 3] = (value - 0.5) * 3.0 * warp;
			if (step_ == -1) at += pull;
			continue;
		}
		sum += value * strength;
		all += strength;
		strength *= noise.w;
		often *= 2.0;
	}
	if (cells) {
		vec3 corner = floor(at - 0.5), chosen = corner;
		float best = 1e9;
		for (int index = 0; index < corners; index++) {
			vec3 cell = corner + vec3(index & 1, index >> 1 & 1, index >> 2);
			vec3 to = cell + 0.5 + (LookHash3(cell) - 0.5) * 0.7 - at;
			float far = dot(to, to);
			if (far >= best) continue;
			best = far;
			chosen = cell;
		}
		return kind == SHELL_NOISE_CELLS ? LookHash(chosen + 71.0) : 1.0 - sqrt(best);
	}
	sum /= all;
	return kind == SHELL_NOISE_RIDGES ? 1.0 - abs(sum * 2.0 - 1.0) : sum;
}

// How much of a place each biome has: its noise, laid over the biome it lies in, less what the
// later ones claim. `at` is in shares of `size`, turned by `SHELL_TURN`.
// `needs` has a bit for each biome that is asked, and the others are not worked out.
void ReadBiomes(sampler2D from, int count, int needs, int corners, vec3 at, float up, out float left[SCATTER_MOST_BIOMES], out float own[SCATTER_MOST_BIOMES]) {
	for (int index = 0; index < count; index++) {
		if ((needs >> index & 1) == 0) continue;
		int texel = SCATTER_BIOME + index * SCATTER_BIOME_TEXELS;
		vec4 noise = texelFetch(from, ivec2(texel, 0), 0), edge = texelFetch(from, ivec2(texel + 1, 0), 0);
		vec4 laid = texelFetch(from, ivec2(texel + 2, 0), 0);
		float weight = 1.0;
		if (edge.z > -1.0)
			weight = smoothstep(edge.z - edge.w, edge.z + edge.w, BiomeNoiseAt(noise, edge.x, at / noise.y + edge.y, corners));
		if (laid.z != 0.0) {
			float need = abs(laid.z) * 1.15;
			weight *= smoothstep(need - 0.65, need - 0.25, (laid.z > 0.0 ? up : -up) * 0.9);
		}
		int in_ = int(laid.w);
		float around = in_ >= 0 ? own[in_] : 1.0;
		int mix_ = int(laid.x);
		own[index] = mix_ == SHELL_MIX_OUTSIDE ? around * (1.0 - weight) : mix_ == SHELL_MIX_INSIDE ? around * weight : in_ >= 0 ? max(around, weight) : weight;
		left[index] = own[index];
		if (laid.y > 0.0)
			for (int before = 0; before < index; before++) left[before] *= 1.0 - laid.y * own[index];
	}
}

// One piece's numbers, lengths in metres.
struct ScatterPiece {
	int Shape, In, Needs;
	float Tall, Spacing, Density, Gather, Stray, Width;
	float Uneven, Lean, Count, Rows, Leaf, Point, Cup, Stem, Head, Spots, Vary, Shine;
	int Picture;
	vec3 Root, Tip, Heart, Stalk;
	// Of a block of cells: the row it begins at, the cells on a side, the layers and how far each piece
	// is turned its own way.
	vec4 Mask;
};

// Whether a shape is a block of cells, somebody's own or one of the engine's.
bool ScatterMasked(int shape) {
	return shape >= SHELL_SHAPE_CUSTOM;
}

// What says where it stands. The rest is read by `ReadShape` once one is near: most slices of most
// pieces never get that far.
ScatterPiece ReadPiece(sampler2D from, int texel, vec4 first, float size, float height) {
	ScatterPiece p;
	vec4 second = texelFetch(from, ivec2(texel + 1, 0), 0), third = texelFetch(from, ivec2(texel + 2, 0), 0);
	p.Shape = int(first.x), p.In = int(first.w), p.Tall = first.y * height, p.Spacing = first.z * size;
	p.Density = second.x, p.Gather = second.y, p.Stray = second.z, p.Width = second.w;
	p.Uneven = third.x, p.Lean = third.y, p.Count = third.z, p.Rows = third.w;
	return p;
}

void ReadShape(sampler2D from, int texel, inout ScatterPiece p) {
	vec4 t[6];
	for (int at = 0; at < 6; at++) t[at] = texelFetch(from, ivec2(texel + 3 + at, 0), 0);
	p.Leaf = t[0].x, p.Point = t[0].y, p.Cup = t[0].z, p.Stem = t[0].w;
	p.Head = t[1].x, p.Spots = t[1].y, p.Vary = t[1].z, p.Picture = int(t[1].w);
	p.Root = t[2].rgb, p.Shine = t[2].w, p.Tip = t[3].rgb, p.Needs = int(t[3].w);
	p.Heart = t[4].rgb, p.Stalk = t[5].rgb;
	p.Mask = ScatterMasked(p.Shape) ? texelFetch(from, ivec2(texel + 9, 0), 0) : vec4(0.0);
}

// How far a seat may stray from the middle of its cell. Leaves may lie over their neighbours, heads
// stand a little apart from them.
float ScatterStray(ScatterPiece p) {
	return p.Stray * (p.Shape == SHELL_SHAPE_TUFT ? 0.8 : p.Shape == SHELL_SHAPE_SCALE ? 0.6
					  : p.Shape == SHELL_SHAPE_RING ? 1.0 - p.Width * 0.15 : max(0.95 - p.Width * 0.55, 0.3));
}

// A place in the cells of a piece's seats, one to a cell.
vec3 ScatterCells(ScatterPiece p, vec3 foot, int index, int row, float seed) {
	return foot / p.Spacing + float(index) * 17.3 + seed + float(row) * vec3(5.37, 9.71, 7.53);
}

// The two ways of the ground at a place, and the way scales hang there: down the slope, and on
// the level each its own way.
vec2 ScatterDown(vec3 normal, float level, out vec3 right, out vec3 ahead) {
	ScatterFrame(normal, right, ahead);
	vec3 fall = SHELL_TURN * vec3(0.0, -1.0, 0.0);
	return vec2(dot(fall, right), dot(fall, ahead)) * smoothstep(0.05, 0.3, 1.0 - abs(level));
}

// Which way the drawing of a block of cells lies along the ground, as the direction of its rows. Its
// top is up a wall, and on level ground it is to the north. `random` turns it as far as it may.
vec2 ScatterMaskWay(ScatterPiece p, vec3 normal, float level, vec3 right, vec3 ahead, float random) {
	vec3 top = SHELL_TURN * (abs(level) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(0.0, 0.0, -1.0));
	float turn = atan(-dot(top, right), dot(top, ahead)) + (random - 0.5) * p.Mask.w * 6.2831853;
	return vec2(cos(turn), sin(turn));
}

// How far a piece of full size reaches: half the width of its tile, metres. `spread` is how that grows
// with the square of the height, `stalk` up to which share of it there is a stalk alone and `thin` how
// much of the width that takes.
float ScatterReach(ScatterPiece p, out float spread, out float stalk, out float thin) {
	spread = 0.0, stalk = 0.0, thin = 1.0;
	float reach = (p.Shape == SHELL_SHAPE_SCALE ? 0.66 : 0.4) * p.Width * p.Spacing;
	if (p.Shape == SHELL_SHAPE_TUFT) {
		spread = p.Lean * SCATTER_POINT_LEAN * 2.4;
		return p.Spacing * 0.65 * max(p.Width, 0.1) * (1.0 + spread);
	}
	if (p.Shape == SHELL_SHAPE_SCALE) return reach * clamp(p.Leaf, 1.0, 1.42);
	if (ScatterMasked(p.Shape)) return reach * (1.0 + 0.45 * p.Lean);
	if (p.Shape == SHELL_SHAPE_BLOOM || p.Shape == SHELL_SHAPE_CAP) {
		float lean = 0.64 * p.Lean;
		stalk = p.Shape == SHELL_SHAPE_BLOOM ? 0.75 * (1.0 - p.Head) : max(1.0 - 1.5 * p.Head, 0.0);
		thin = min((lean + 0.7 * p.Stem + 0.06) / (1.0 + lean), 1.0);
		return reach * (1.0 + lean);
	}
	return reach;
}

#endif
