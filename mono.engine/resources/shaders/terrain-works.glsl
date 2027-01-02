// The roads and pads of smooth ground: how much of a place each covers with its layer, near
// with wheel tracks and ragged edges, and far off by the share of the pixel it lies in.
//
// Include after `terrain-weights.glsl` and `terrain-rivers.glsl`, whose buffer they lie in
// behind the rivers. The table is `PackTerrainWorks`'s.
const uint TERRAIN_WORK_PAD = 0x80000000u;

// Metres from the middle of a road that its wheels go, and half the width of a track.
// `TerrainWorks::CoverAt` has the same for plants.
const float TERRAIN_WHEEL = 0.85;
const float TERRAIN_TRACK = 0.2;

void TerrainWorkPut(inout TerrainWorkCover cover, uint id, float share) {
	if (share <= 0.0) return;
	// Two of one layer are one.
	if (id == cover.Ids.x) {
		cover.Shares.x = max(cover.Shares.x, share);
	} else if (share > cover.Shares.x) {
		cover = TerrainWorkCover(uvec2(id, cover.Ids.x), vec2(share, cover.Shares.x));
	} else if (id == cover.Ids.y) {
		cover.Shares.y = max(cover.Shares.y, share);
	} else if (share > cover.Shares.y) {
		cover.Ids.y = id;
		cover.Shares.y = share;
	}
}

// What a work covers of a pixel `width` metres wide, `away` metres from its middle line, or
// from its middle for a pad. `rough` is -0.5 to 0.5 and wanders along the ground.
float TerrainWorkShare(float away, float half_, float wear, float rough, float width, bool wheels) {
	float soft = 0.05 + 0.3 * wear + 0.5 * width;
	float near = 1.0 - smoothstep(-soft, soft, away - half_ + wear * (0.12 + 1.3 * rough));
	// Under a pixel's width it is what the pixel holds of it.
	float held = max(min(away + 0.5 * width, half_) - max(away - 0.5 * width, -half_), 0.0) / max(width, 1e-3);
	float share = mix(near, held, smoothstep(0.5, 1.5, width / half_));
	if (wheels) {
		// Grass is left between the tracks and beside them, thinner where it was driven on.
		float beside = abs(away - min(0.55 * half_, TERRAIN_WHEEL)) + 0.35 * rough;
		float left = smoothstep(TERRAIN_TRACK, TERRAIN_TRACK + 0.3 + 0.5 * width, beside);
		share *= 1.0 - min(1.4 * wear, 0.92) * smoothstep(0.9, 1.3, half_) * mix(left, 0.55, smoothstep(0.35, 1.2, width));
	}
	return share;
}

// @param at    Metres from the world's zero.
// @param atX   What that changes by to the next pixel along each side of the picture.
// @param head  The first word of the works in the buffer.
// @param noise The same place where the noise repeats.
// @param shore Metres from the edge of the nearest river. No road goes into one.
TerrainWorkCover TerrainWorksAt(vec2 at, vec2 atX, vec2 atY, uint head, vec2 noise, float shore, float wide) {
	TerrainWorkCover cover = TERRAIN_NO_WORKS;
	ivec2 squares = ivec2(terrainRivers.Words[head], terrainRivers.Words[head + 1u]);
	vec2 low = uintBitsToFloat(uvec2(terrainRivers.Words[head + 2u], terrainRivers.Words[head + 3u]));
	float side = uintBitsToFloat(terrainRivers.Words[head + 4u]);
	ivec2 square = ivec2(floor((at - low) / side));
	if (any(lessThan(square, ivec2(0))) || any(greaterThanEqual(square, squares))) return cover;
	uint first = terrainRivers.Words[head + 5u] + uint(square.y * squares.x + square.x);
	uint entry = terrainRivers.Words[first], end = terrainRivers.Words[first + 1u];
	if (entry == end) return cover;
	uint entries = terrainRivers.Words[head + 6u], rows = terrainRivers.Words[head + 7u];
	float rough = TerrainNoise(noise, 1.0, wide) * 0.45 + TerrainNoise(noise, 4.0, wide) * 0.55 - 0.5;
	// The road whose pieces are being gone through: the nearest of them so far.
	uint kind = ~0u;
	// Rain washes a dirt road out and grass or sand comes back over it, at some places more than at others.
	float kept = TerrainNoise(noise, 16.0, wide) * 0.6 + TerrainNoise(noise, 4.0, wide) * 0.4;
	kept = smoothstep(0.2, 0.62, kept);
	float away = 1e9, half_ = 1.0;
	vec2 out_ = vec2(1.0, 0.0);
	for (; entry <= end; ++entry) {
		uint row = entry < end ? terrainRivers.Words[entries + entry] : TERRAIN_WORK_PAD;
		vec4 from = vec4(0.0);
		uint now = ~0u;
		if ((row & TERRAIN_WORK_PAD) == 0u) {
			from = RiverRow(rows, row);
			now = floatBitsToUint(from.w);
		}
		if (now != kind) {
			if (kind != ~0u) {
				float width = max(abs(dot(out_, atX)) + abs(dot(out_, atY)), 1e-3);
				float wear = float(kind >> 8 & 255u) / 255.0;
				TerrainWorkPut(
					cover, kind & 255u,
					TerrainWorkShare(away, half_, wear, rough, width, true) * mix(1.0, mix(0.35, 0.95, kept), min(1.4 * wear, 1.0))
				);
			}
			kind = now;
			away = 1e9;
		}
		if (entry == end) break;
		if (now != ~0u) {
			vec3 to = RiverRow(rows, row + 1u).xyz;
			vec2 way = to.xy - from.xy, off = at - from.xy;
			float along = clamp(dot(off, way) / max(dot(way, way), 1e-6), 0.0, 1.0);
			off -= way * along;
			float far = length(off);
			if (far < away) {
				away = far;
				half_ = max(mix(from.z, to.z, along), 1e-2);
				out_ = far > 1e-2 ? off / far : normalize(vec2(-way.y, way.x) + vec2(0.0, 1e-9));
			}
			continue;
		}
		row &= ~TERRAIN_WORK_PAD;
		vec4 pad = RiverRow(rows, row), more = RiverRow(rows, row + 1u);
		uint kindOf = floatBitsToUint(more.w);
		vec2 off = at - pad.xy;
		vec2 turned = abs(vec2(dot(off, more.xy), dot(off, vec2(-more.y, more.x)))) - (pad.zw - more.z);
		float edge = length(max(turned, 0.0)) + min(max(turned.x, turned.y), 0.0) - more.z;
		float half2 = min(pad.z, pad.w);
		TerrainWorkPut(
			cover, kindOf & 255u,
			TerrainWorkShare(max(edge + half2, 0.0), half2, float(kindOf >> 8 & 255u) / 255.0, rough, wide, false)
		);
	}
	// Past these widths a pixel holds more than its one square knows of.
	cover.Shares *= smoothstep(0.2, 1.4, shore) * (1.0 - smoothstep(side * 0.4, side, wide));
	return cover;
}
