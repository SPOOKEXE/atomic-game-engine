// Finds every piece a stack of biomes grows on a mesh, once, and writes it down as a point. The
// slices then draw a small quad for each point (`fin-corner.glsl`) and ask nothing about seats or
// biomes, where `ReadScatter` alone has to look both up again for each pixel of each slice.
//
// Seats are the cells of `ScatterCells`, the same as there. A workgroup takes one triangle and one
// piece and walks the cells within reach of the triangle's plane. A seat belongs to the triangle
// that its foot on the skin lies in. The first run only counts, the second one writes.

#include "engine-noise.glsl"
#include "engine-scatter-stack.glsl"

layout(local_size_x = 64) in;

layout(set = 0, binding = 0) uniform sampler2D stack;
#ifndef POINTS_PACKED
layout(set = 0, binding = 1, std430) readonly buffer Vertices { uint words[]; } vertices;
#endif
layout(set = 0, binding = 2, std430) readonly buffer Indices { uint rows[]; } indices;
// How many of each piece there are; the second run starts at where each one's begin.
layout(set = 1, binding = 0, std430) buffer Counts { uint rows[]; } counts;
// `ScatterPoint` in ScatterPoints.hpp.
layout(set = 1, binding = 1, std430) writeonly buffer Points { uvec4 rows[]; } points;
layout(set = 2, binding = 0) uniform Job {
	vec4 Scale;    // of the instance; w: metres a length of 1 in the stack is
	vec4 Up;       // the world's up in the space the stack lies in; w: 1 where that is the world
	vec4 Place;    // of the instance in the world
	vec4 Turn;
	uint FirstIndex, Triangles;
	int VertexOffset;
	uint Capacity; // 0 only counts
} job;

const uint GROUPS_ACROSS = 32768u;

vec3 Turned(vec4 turn, vec3 along) {
	vec3 twice = 2.0 * cross(turn.xyz, along);
	return along + turn.w * twice + cross(turn.xyz, twice);
}

void LoadCorner(uint index, out vec3 place, out vec3 normal) {
	uint vertex = uint(int(indices.rows[index]) + job.VertexOffset);
#ifdef POINTS_PACKED
	place = PackedPosition(vertex);
	normal = PackedNormal(vertex);
#else
	uint at = vertex * 12u;
	place = uintBitsToFloat(uvec3(vertices.words[at], vertices.words[at + 1u], vertices.words[at + 2u]));
	normal = uintBitsToFloat(uvec3(vertices.words[at + 3u], vertices.words[at + 4u], vertices.words[at + 5u]));
#endif
	// `EngineRestVertex`: the space the surface lays its patterns in, turned.
	place *= job.Scale.xyz;
	normal = normal / max(abs(job.Scale.xyz), vec3(1e-6)) * sign(job.Scale.xyz + vec3(1e-9));
	if (job.Up.w > 0.5) {
		place = Turned(job.Turn, place) + job.Place.xyz;
		normal = Turned(job.Turn, normal);
	}
	place = SHELL_TURN * place;
	normal = SHELL_TURN * (normal / max(length(normal), 1e-6));
}

vec3 Barycentric(vec3 a, vec3 b, vec3 c, vec3 at) {
	vec3 ab = b - a, ac = c - a, ap = at - a;
	float bb = dot(ab, ab), bc = dot(ab, ac), cc = dot(ac, ac), pb = dot(ap, ab), pc = dot(ap, ac);
	float over = 1.0 / (bb * cc - bc * bc);
	float v = (cc * pb - bc * pc) * over, w = (bb * pc - bc * pb) * over;
	return vec3(1.0 - v - w, v, w);
}

// Whether a piece with the random numbers of its seat grows at a root, given turned in metres,
// and how much of the place its biome has.
bool Grows(ScatterPiece p, int biomes, int corners, vec3 root, vec3 cells, float up, float least, out float there) {
	there = 1.0;
	if (p.In >= 0) {
		float own[SCATTER_MOST_BIOMES], left[SCATTER_MOST_BIOMES];
		ReadBiomes(stack, biomes, p.Needs, corners, root / job.Scale.w, up, own, left);
		there = own[p.In];
	}
	if (least > p.Density * there) return false;
	if (p.Gather <= 0.0) return true;
	return least <= p.Density * there * mix(1.0, smoothstep(0.45, 0.62, LookNoise(cells * 0.31 + 5.0)), p.Gather);
}

// How far from the skin a tuft's seat may be, in spacings, and how far one that only fills a gap.
const float TUFT_NEAR = 0.55, TUFT_SPARE = 1.0;

// Whether a tuft with its seat near the skin stands next to a foot. Everything is in spacings.
bool HasTuft(ScatterPiece p, vec3 cell, vec3 foot, vec3 normal) {
	for (int at = 0; at < 27; at++) {
		vec3 other = cell + vec3(at % 3, at / 3 % 3, at / 9) - 1.0;
		vec3 to = other + 0.5 + (LookHash3(other) - 0.5) * ScatterStray(p) - foot;
		float off = dot(to, normal);
		if (abs(off) <= TUFT_NEAR && dot(to, to) - off * off < 0.2) return true;
	}
	return false;
}

ScatterPiece PieceAt(int index) {
	int texel = SCATTER_PIECE + index * SCATTER_PIECE_TEXELS;
	ScatterPiece p = ReadPiece(stack, texel, texelFetch(stack, ivec2(texel, 0), 0), job.Scale.w, 1.0);
	ReadShape(stack, texel, p);
	return p;
}

// How dark it is under the pieces that are taller than this one and near its root.
float ShadeAt(int before, int biomes, int corners, float seed, vec3 root, vec3 normal, float up, float tall) {
	float most = 0.0;
	for (int index = 0; index < before; index++) {
		ScatterPiece p = PieceAt(index);
		if (p.Shape == SHELL_SHAPE_TUFT || p.Shape == SHELL_SHAPE_SCALE) continue;
		vec3 cells = ScatterCells(p, root, index, 0, seed), corner = floor(cells - 0.5);
		for (int seat = 0; seat < corners; seat++) {
			vec3 cell = corner + vec3(seat & 1, seat >> 1 & 1, seat >> 2 & 1);
			vec3 own = LookHash3(cell), more = LookHash3(cell + 53.0);
			vec3 along = cell + 0.5 + (own - 0.5) * ScatterStray(p) - cells;
			float off = dot(along, normal);
			along -= normal * off;
			float close = 0.5 + (fract(more.z * 43.0) - 0.5) * 0.5 - abs(off);
			if (close <= 0.0 || more.y > p.Density) continue;
			float large = (1.0 - p.Uneven * 0.6 * more.x) * smoothstep(0.0, 0.12, close);
			float reach = 0.4 * p.Width * p.Spacing * large, far = length(along) * p.Spacing;
			if (tall * 0.5 >= p.Tall * large * (p.Shape == SHELL_SHAPE_RING ? 0.35 : 0.7)) continue;
			float dark = 0.5 * (1.0 - smoothstep(reach * 0.35, reach * 1.45, far)), there;
			if (dark <= most) continue;
			if (Grows(p, biomes, corners, root + along * p.Spacing, cells + along, up, more.y, there)) most = dark;
		}
	}
	return most;
}

vec2 Octahedral(vec3 n) {
	n /= abs(n.x) + abs(n.y) + abs(n.z);
	vec2 folded = (1.0 - abs(n.yx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
	return n.z >= 0.0 ? n.xy : folded;
}

uint Byte(float value, int at) {
	return uint(clamp(value, 0.0, 1.0) * 255.0 + 0.5) << at;
}

void main() {
	uint triangle = gl_WorkGroupID.x + gl_WorkGroupID.z * GROUPS_ACROSS;
	if (triangle >= job.Triangles) return;
	int index = int(gl_WorkGroupID.y);
	ScatterPiece p = PieceAt(index);
	if (p.Density <= 0.0 || p.Tall <= 0.0) return;
	vec4 head = texelFetch(stack, ivec2(0, 0), 0), more_ = texelFetch(stack, ivec2(1, 0), 0);
	int biomes = int(head.x), corners = int(more_.y);
	float seed = more_.x;
	bool tufted = p.Shape == SHELL_SHAPE_TUFT, scaled = p.Shape == SHELL_SHAPE_SCALE;

	vec3 a, b, c, na, nb, nc;
	uint first = job.FirstIndex + triangle * 3u;
	LoadCorner(first, a, na);
	LoadCorner(first + 1u, b, nb);
	LoadCorner(first + 2u, c, nc);
	vec3 ab = (b - a) / p.Spacing, ac = (c - a) / p.Spacing, bc = ac - ab, face = cross(ab, ac);
	float area = length(face);
	// One that is all but a line has no plane to speak of, and no room for a foot.
	if (area < 1e-4 * max(dot(ab, ab), max(dot(ac, ac), dot(bc, bc))) || area < 1e-8) return;
	// Out of the skin, whichever way the triangle winds.
	face *= (dot(na + nb + nc, face) < 0.0 ? -1.0 : 1.0) / area;
	vec3 sides = abs(face);
	int w = sides.x >= sides.y && sides.x >= sides.z ? 0 : sides.y >= sides.z ? 1 : 2, u = (w + 1) % 3, v = (w + 2) % 3;
	// How far from the plane the middle of a cell may be whose seat still counts.
	float depth = ((tufted ? TUFT_SPARE : 0.75) + 0.5 * dot(sides, vec3(ScatterStray(p)))) / sides[w];

	for (int row = 0; row < (scaled ? int(p.Rows) : 1); row++) {
		vec3 shift = ScatterCells(p, vec3(0.0), index, row, seed), ca = a / p.Spacing + shift, cb = b / p.Spacing + shift, cc = c / p.Spacing + shift;
		vec3 low = min(ca, min(cb, cc)), high = max(ca, max(cb, cc));
		ivec2 least = ivec2(floor(vec2(low[u], low[v]) - 1.3)), most = ivec2(floor(vec2(high[u], high[v]) + 1.3));
		int wide = most.x - least.x + 1, all = wide * (most.y - least.y + 1);
		for (int at = int(gl_LocalInvocationID.x); at < all; at += 64) {
			vec3 cell;
			cell[u] = float(least.x + at % wide);
			cell[v] = float(least.y + at / wide);
			float middle = ca[w] - ((cell[u] + 0.5 - ca[u]) * face[u] + (cell[v] + 0.5 - ca[v]) * face[v]) / face[w] - 0.5;
			for (float up_ = ceil(middle - depth); up_ <= middle + depth; up_ += 1.0) {
				cell[w] = up_;
				vec3 own = LookHash3(cell), more = LookHash3(cell + 53.0);
				if (more.y > p.Density) continue;
				vec3 seat = cell + 0.5 + (own - 0.5) * ScatterStray(p);
				// Its foot, along the normal the skin has there.
				vec3 normal = face, foot, share;
				for (int step_ = 0; step_ < 2; step_++) {
					foot = seat - normal * (dot(seat - ca, face) / dot(normal, face));
					share = Barycentric(ca, cb, cc, foot);
					vec3 smooth_ = clamp(share, 0.0, 1.0);
					smooth_ = normalize(na * smooth_.x + nb * smooth_.y + nc * smooth_.z + face * 1e-4);
					normal = dot(smooth_, face) > 0.3 ? smooth_ : face;
				}
				if (min(share.x, min(share.y, share.z)) < 0.0) continue;
				float off = abs(dot(seat - foot, normal));
				float close = 0.5 + (fract(more.z * 43.0) - 0.5) * (scaled ? 0.2 : 0.5) - off;
				if (tufted ? off > TUFT_SPARE : close <= 0.0) continue;
				// On skin that lies across the lattice the seats near it leave gaps.
				if (tufted && off > TUFT_NEAR && HasTuft(p, cell, foot, normal)) continue;

				vec3 root = (foot - shift) * p.Spacing, rest = root * SHELL_TURN, stands = normal * SHELL_TURN;
				float up = dot(stands, job.Up.xyz), level = stands.y, there;
				bool world = job.Up.w > 0.5;
				if (world) {
					// Points are kept in the mesh's space, whatever they were found in.
					vec4 back = vec4(-job.Turn.xyz, job.Turn.w);
					rest = Turned(back, rest - job.Place.xyz);
					stands = Turned(back, stands);
				}
				if (!Grows(p, biomes, corners, root, foot, up, more.y, there)) continue;
				// Tufts at the edge of their place are low, and pieces that are nearly another
				// part's are small, so that none is ever cut.
				float large = tufted ? (1.0 - p.Uneven * 0.5 * more.x) * mix(0.45, 1.0, there)
									: (1.0 - p.Uneven * 0.6 * more.x) * smoothstep(0.0, 0.12, close);
				if (large < 0.05) continue;
				uint slot = atomicAdd(counts.rows[index], 1u);
				if (slot >= job.Capacity) continue;

				// What stands over half of a piece leaves it in the dark.
				float shade = ShadeAt(index, biomes, corners, seed, root, normal, up, p.Tall * large);
				float spread, stalk, thin, reach = ScatterReach(p, spread, stalk, thin) * (tufted ? 1.0 : large);
				// Which way it is turned. Shingles hang down the slope.
				float turn = more.y / p.Density * 37.0;
				if (scaled) {
					vec3 right, ahead;
					vec2 down = ScatterDown(normal, level, right, ahead), stray = fract(own * 7.0 + more).yz - 0.5;
					vec2 way = down + stray * p.Lean * 1.6 + 1e-4;
					turn = atan(way.y, way.x) / 6.2832 + 1.0;
				} else if (ScatterMasked(p.Shape)) {
					vec3 right, ahead;
					ScatterFrame(normal, right, ahead);
					vec2 way = ScatterMaskWay(p, normal, level, right, ahead, fract(own.x * 7.0 + more.x));
					turn = atan(way.y, way.x) / 6.2832 + 1.0;
				}
				uint variant = uint(more.z * 97.0) % SCATTER_SHAPE_VARIANTS;
				// How high it lies among its like: a scale as its picture does (`own` in scatter-shapes.comp),
				// and a little as chance has it, so that no two share a plane.
				float lies = 0.5 + (own.y - 0.5) * 0.2;
				if (scaled) lies += LookHash3(vec3(3.0, float(variant) + 11.0, 7.0)).x - 0.5;
				points.rows[slot * 2u] = uvec4(floatBitsToUint(rest), packSnorm2x16(Octahedral(stands)));
				points.rows[slot * 2u + 1u] = uvec4(
					variant | (world ? 1u << 7 : 0u) | (tufted ? 1u << 6 : 0u) | Byte(thin, 8) | uint(fract(turn) * 65535.0) << 16,
					Byte(0.5 + (more.z - 0.5) * p.Vary * 0.7, 0) | Byte(mix(1.0, max(1.0 - shade, 0.15), head.w), 8) | Byte(p.Shine, 16) | Byte(lies, 24),
					packHalf2x16(vec2(reach, spread)),
					packHalf2x16(vec2(p.Tall * large, stalk))
				);
			}
		}
	}
}
