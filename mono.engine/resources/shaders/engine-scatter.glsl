// engine/scatter: the pieces of a stack of biomes, as things cut into the slices of
// `engine/shell`. `scene/materials/ScatterStyle.hpp` says what each number does; its packer
// writes the texels read here, pieces sorted by height and hidden ones left out.
//
// A piece is asked for by its shape first, which is cheap and mostly says no. Only a place that
// something covers reads the biomes, and at the piece's root, so an edge never cuts a piece.
// Everything but a tuft is a height over the ground: a slice shows it where it lies within one
// gap below the slice, which leaves no steps to a slanted eye, and its normal is worked out.
//
// A driver pastes every call in and unrolls every loop whose end it knows, and then takes minutes
// over this file. So the loops end at numbers out of the texture, and what is long is called from
// as few places as it can be.

#include "engine-scatter-shape.glsl"

// What a tuft, a shingle and any other piece look like from far off: where between the colours of its
// root and its tip, and how much of the light they lose. Fitted to the ready stacks seen from close by.
const vec2 FAR_TUFT = vec2(0.42, 0.85), FAR_SCALE = vec2(0.55, 0.1), FAR_PIECE = vec2(0.35, 0.3);

// How much of a piece is told apart. Finer than a pixel and a half it is a colour on the ground.
float ScatterSeen(ScatterPiece p, float pixel) {
	float feature = p.Shape == SHELL_SHAPE_TUFT ? p.Spacing / p.Count * 1.4 : p.Spacing * p.Width * 0.5;
	return 1.0 - smoothstep(0.35, 0.9, pixel / feature);
}

// How far apart the slices are: the renderer takes one for each pixel and a half.
float ScatterGap(Shell k, float most) {
	return k.Height / clamp(k.Height / max(k.Pixel, 1e-6) / 1.5, 1.0, most);
}

// Whether the skin has no pieces to look for: the engine draws each of them by itself, found ahead by
// `scatter-points.glsl`, or the part is so far off that none is told apart. The first is so for a surface
// with `#pragma points` once the engine knows them all.
bool ScatterPointed() {
	return lighting.ParameterState.w > 0.5;
}

// A blade of the tuft whose row this is, exactly: `at` is -1 to 1 along the tuft at its roots, `rise` the
// share of its height. `tuft` has the numbers of the whole tuft.
bool ReadScatterBlade(sampler2D shape, int row, int fine, int level, vec4 tuft, vec2 at, float rise, float spread, float gap, out vec4 blade) {
	float far = length(at);
	if (far >= 1.0) return false;
	// From the middle of the texel to the nearest root.
	ivec2 texel = ivec2((at * 0.5 + 0.5) * float(fine));
	blade = texelFetch(shape, texel + ivec2(0, row * fine), level);
	float cell = 1.0 / tuft.x - 1.0, thick = tuft.y * 2.0 * cell, along = rise / max(blade.w, 1e-3);
	if (along >= 1.0) return false;
	vec2 off = (vec2(texel) + 0.5) / float(fine) * 2.0 - 1.0 + (blade.xy * 2.0 - 1.0) * SCATTER_SHAPE_NEAR * cell - at;
	off *= spread;
	// Cut slantwise a leaning blade is long, and between two slices it goes on.
	vec2 out_ = at / max(far, 1e-4);
	float lying = 1.0 + 3.0 * far * (spread - 1.0) * gap / max(thick, 1e-4);
	off -= out_ * dot(off, out_) * (1.0 - 1.0 / clamp(lying, 1.0, 6.0));
	return length(off) <= 0.62 * thick * pow(1.0 - along, 0.7);
}

// The one piece a small quad is of, out of the pictures `scatter-shapes.comp` baked: where
// `surfacePoint` is set the two textures of the material hold those. It goes down the line of sight
// through the slices the quad stands for. `seat` and `own` are what `PlacePiece` in fin-corner.glsl put
// into the vertex channels 2 and 3. `farther` is how much more than the quad's the distance is for each
// height of the piece further down, and then for what was found.
Scattered ReadScatterPoint(sampler2D shape, sampler2D look, Shell k, vec4 seat, vec4 own, inout float farther) {
	Scattered made = Scattered(false, vec3(0.0), vec3(0.0), 0.0, 1.0, vec4(0.0));
	ivec2 size = textureSize(shape, 0);
	int tile = size.y / int(SCATTER_SHAPE_VARIANTS), row = int(seat.w);
	vec2 tiles = vec2(size.x / tile, SCATTER_SHAPE_VARIANTS);
	bool tufted = own.z < 0.0;
	float gap = floor(abs(own.w)) / 4000.0;
	// Coarse where texels are fine, and where slices stand further apart than the baked ones reach.
	vec2 x = dFdx(seat.xy), y = dFdy(seat.xy);
	float wide = sqrt(max(min(dot(x, x), dot(y, y)), 1e-10)), texels = log2(wide * float(tile) * 0.5);
	float apart = tufted ? 0.0 : ceil(log2(gap * SCATTER_SHAPE_LAYERS / SCATTER_SHAPE_DEEP));
	int level = int(clamp(max(floor(texels + 0.5), apart), 0.0, SCATTER_SHAPE_LEVELS - 1.0));
	float step_ = exp2(float(level)), edge = step_ / float(tile);
	vec4 tuft = tufted ? texelFetch(shape, ivec2(tile + tile / 2, row * tile + tile / 2), 0) : vec4(0.0);

	vec2 at = seat.xy, uv = vec2(0.0);
	vec4 cut = vec4(0.0);
	float rise = seat.z, spread = 1.0;
	for (int slice = own.w < 0.0 ? int(SCATTER_SLICES) - 1 : 0; slice < int(SCATTER_SLICES) && rise >= 0.0; slice++) {
		if (tufted) {
			// Blades fall apart from the tuft's middle as they rise. Back at their roots.
			float fall = tuft.z * 4.0;
			spread = 1.0 + fall * rise * rise;
			made.Hit = ReadScatterBlade(shape, row, tile >> level, level, tuft, at * (1.0 + fall) / spread, rise, spread, gap, cut);
		} else if (max(abs(at.x), abs(at.y)) < 1.0) {
			float layer = min(rise * SCATTER_SHAPE_LAYERS, SCATTER_SHAPE_LAYERS - 1e-3);
			uv = (vec2(floor(layer), row) + clamp(at * 0.5 + 0.5, edge, 1.0 - edge)) / tiles;
			cut = textureLod(shape, uv, float(level));
			// All times how much of the texel the piece covers. `x` is up to where it does in this layer.
			made.Hit = cut.a >= 0.5 && fract(layer / step_) * cut.a <= cut.x + 0.02;
		}
		if (made.Hit) break;
		rise -= gap;
		at += own.xy * gap;
	}
	if (!made.Hit) return made;
	farther *= seat.z - rise;

	vec2 slope;
	vec4 worn;
	if (tufted) {
		float far = length(at) * (1.0 + tuft.z * 4.0) * tuft.w;
		worn = textureLod(look, vec2(clamp(rise / max(cut.w, 1e-3), 0.02, 0.98), float(row) + 0.5) / tiles, 0.0);
		worn.rgb *= sqrt(0.75 + 0.5 * cut.z);
		// Its outer blades stand among those of the next tuft.
		worn.a = mix(0.3, 1.0, smoothstep(0.0, 0.8, rise)) * (1.0 - 0.45 * smoothstep(0.2, 0.65, far * 1.3));
		slope = -at * (1.0 + tuft.z * 4.0) * 1.04 * tuft.w;
	} else {
		worn = textureLod(look, uv, float(level));
		slope = (cut.yz / cut.a * 2.0 - 1.0) * SCATTER_SHAPE_SLOPE;
	}
	// A piece a few pixels across has one place to stand for all of it. A steep side or a dark foot
	// there would be a black dot, so it gets as flat and as light as the whole is.
	float blurred = smoothstep(0.25, 1.0, wide);
	slope *= 1.0 - blurred;
	worn.a = mix(worn.a, max(worn.a, 0.8), blurred);
	vec3 right, ahead;
	ScatterFrame(SHELL_TURN * k.N, right, ahead);
	float turn = (fract(seat.w) - 0.05) / 0.9 * 6.2831853;
	vec2 turned = vec2(cos(turn), sin(turn));
	vec3 x_ = right * turned.x + ahead * turned.y, y_ = ahead * turned.x - right * turned.y;
	made.Colour = worn.rgb * worn.rgb * (mod(abs(own.z), 4.0) - 1.0);
	made.Away = -(x_ * slope.x + y_ * slope.y) * SHELL_TURN;
	made.Open = worn.a * (fract(abs(own.w)) * 1.25 - 0.125);
	made.Shine = floor(abs(own.z) / 4.0) / 63.0;
	return made;
}

// The pieces and the ground at a fragment. `base` is how high above the skin their feet are, metres,
// `up` how far the skin faces up. `pictures` is a sheet of four by four, or unbound. With `pointed`
// the pieces are drawn by themselves, and this is the skin under them.
Scattered ReadScatter(sampler2D from, sampler2D pictures, bool pictured, Shell k, float size, float base, float up, bool pointed) {
	Scattered made = Scattered(false, vec3(0.0), vec3(0.0), 0.0, 1.0, vec4(0.0));
	vec4 head = texelFetch(from, ivec2(0, 0), 0);
	int biomes = int(head.x), pieces = int(head.y);
	vec4 more_ = texelFetch(from, ivec2(1, 0), 0);
	float seed = more_.x;
	int corners = int(more_.y);
	float h = k.S * k.Height - base;
	// Under the feet of the pieces there is only the colour they have from far off.
	bool under = h < -1e-5;
	float room = max(k.Height - base, 1e-5);
	float gap = ScatterGap(k, head.z);
	vec3 foot = SHELL_TURN * k.P, normal = SHELL_TURN * k.N, right, ahead;
	vec2 down = ScatterDown(normal, k.N.y, right, ahead);

	bool skin = under || k.S <= 1e-4;
	float here[SCATTER_MOST_BIOMES], root[SCATTER_MOST_BIOMES], laid[SCATTER_MOST_BIOMES];
	if (skin && biomes > 0) {
		ReadBiomes(from, biomes, ~0, corners, foot / size, up, here, laid);
		for (int index = 0; index < biomes; index++) {
			vec4 ground = texelFetch(from, ivec2(SCATTER_BIOME + index * SCATTER_BIOME_TEXELS + 4, 0), 0);
			// What a biome claims keeps the ground it had, unless the claimer brings its own.
			made.Ground = mix(made.Ground, vec4(ground.rgb, 1.0), laid[index] * ground.a);
		}
	}
	float shade = 1.0, best = -1.0;
	vec4 speck = vec4(0.0);
	vec3 other = vec3(0.0);
	// First every seat near this place is noted, a bit for each, and only then are pieces worked
	// out, one noted seat after another. Pixels are shaded in batches that wait for one another, so
	// a piece worked out inside the search would cost as if every seat had one.
	uvec4 near = uvec4(0u);
	uvec2 whose = uvec2(0u);
	int sets = 0;
	for (int index = 0; index < pieces && sets < 16; index++) {
		int texel = SCATTER_PIECE + index * SCATTER_PIECE_TEXELS;
		vec4 first = texelFetch(from, ivec2(texel, 0), 0);
		// They come tallest first, so none after this one reaches here either.
		if (h > first.y * room) break;
		ScatterPiece p = ReadPiece(from, texel, first, size, room);
		bool tufted = p.Shape == SHELL_SHAPE_TUFT, scaled = p.Shape == SHELL_SHAPE_SCALE;
		float seen = ScatterSeen(p, k.Pixel);
		if (skin && (seen < 1.0 || tufted || scaled)) {
			ReadShape(from, texel, p);
			float there = p.In >= 0 ? here[p.In] : 1.0;
			float covers = clamp(p.Density * there * (tufted || scaled ? 1.0 : p.Width * p.Width * 0.5), 0.0, 1.0);
			if (tufted || scaled || pointed) shade *= 1.0 - covers * seen * 0.55;
			if (tufted || scaled) {
				made.Ground = mix(made.Ground, vec4(p.Root, 1.0), covers * seen * 0.8);
			}
			// Too fine to be told apart it is its mean colour, and as dark as its own shade makes it: the
			// foot of a thing takes more of the picture than its top, and grass is mostly gaps.
			float blurred = covers * (1.0 - seen);
			float tone = tufted ? FAR_TUFT.x : scaled ? FAR_SCALE.x : FAR_PIECE.x;
			made.Ground = mix(made.Ground, vec4(mix(p.Root, p.Tip, tone), 1.0), blurred);
			shade *= 1.0 - blurred * (tufted ? FAR_TUFT.y : scaled ? FAR_SCALE.y : FAR_PIECE.y);
		}
		// Pieces drawn by themselves cover the skin, and what is seen between them needs no more.
		if (under || seen <= 0.02 || pointed) continue;
		// Shingles lie over one another, so they have a set of seats for each row.
		for (int row = 0; row < (scaled ? int(p.Rows) : 1) && sets < 16; row++) {
			vec3 cells = ScatterCells(p, foot, index, row, seed), corner = floor(cells - 0.5);
			float nearest = 1e9;
			uint found = 0u;
			for (int seat = 0; seat < corners; seat++) {
				vec3 cell = corner + vec3(seat & 1, seat >> 1 & 1, seat >> 2 & 1);
				vec3 to = cell + 0.5 + (LookHash3(cell) - 0.5) * ScatterStray(p) - cells;
				float off = dot(to, normal), far = dot(to, to) - off * off;
				if (tufted) {
					// Grass is of its nearest tuft.
					far += off * off * 0.4;
					if (far < nearest) found = 1u << seat;
					nearest = min(nearest, far);
				} else if (far < 0.36 * p.Width * p.Width * (scaled ? 2.73 : 1.0) && abs(off) < 0.75) {
					found |= 1u << seat;
				}
			}
			near[sets >> 2] |= found << (sets & 3) * 8;
			whose[sets >> 3] |= uint(index) << (sets & 7) * 4;
			// Which row it is follows from how many sets before it are of the same piece.
			sets++;
		}
	}
	// The piece that shades this place most. Whether it grows is asked at the end: a slice with
	// nothing on it needs no shade.
	float over = 0.0, overLeast = 0.0;
	vec3 overRoot = vec3(0.0);
	int overIn = -1, overNeeds = 0;
	for (int word = 0; word < 4;) {
		if (near[word] == 0u) {
			word++;
			continue;
		}
		int bit = findLSB(near[word]);
		near[word] &= near[word] - 1u;
		int set = word * 4 + (bit >> 3), seat = bit & 7;
		int index = int(whose[set >> 3] >> (set & 7) * 4 & 15u), row = 0;
		while (row < 3 && set - row > 0 && int(whose[set - row - 1 >> 3] >> (set - row - 1 & 7) * 4 & 15u) == index) row++;
		int texel = SCATTER_PIECE + index * SCATTER_PIECE_TEXELS;
		ScatterPiece p = ReadPiece(from, texel, texelFetch(from, ivec2(texel, 0), 0), size, room);
		bool tufted = p.Shape == SHELL_SHAPE_TUFT, scaled = p.Shape == SHELL_SHAPE_SCALE;

		vec3 cells = ScatterCells(p, foot, index, row, seed);
		vec3 cell = floor(cells - 0.5) + vec3(seat & 1, seat >> 1 & 1, seat >> 2 & 1);
		vec3 own = LookHash3(cell), more = LookHash3(cell + 53.0);
		vec3 along = cell + 0.5 + (own - 0.5) * ScatterStray(p) - cells;
		float off = dot(along, normal);
		along -= normal * off;
		// Every seat has its own distance from the skin at which it still grows. They are
		// spread so that skin between two sheets of seats has as many as skin along one.
		float close = 0.5 + (fract(more.z * 43.0) - 0.5) * (scaled ? 0.2 : 0.5) - abs(off);
		if ((!tufted && close <= 0.0) || more.y > p.Density) continue;
		float tall = p.Tall, reach = 0.0, far = length(along) * p.Spacing;
		if (tufted) {
			if (best >= h + gap) continue;
			tall *= 1.0 - p.Uneven * 0.5 * more.x;
			// Blades have not fallen further apart than this at the slice.
			float rise = h / max(tall, 1e-5);
			if (rise > 1.0 || far > p.Spacing * 0.65 * max(p.Width, 0.1) * (1.0 + p.Lean * 2.4 * rise * rise)) continue;
		} else {
			// Those that are nearly another part's are small, so that none is ever cut.
			float large = (1.0 - p.Uneven * 0.6 * more.x) * smoothstep(0.0, 0.12, close);
			reach = (scaled ? 0.66 : 0.4) * p.Width * p.Spacing * large;
			tall *= large;
			if (far > reach * 1.5 || h > tall * 1.2) continue;
		}
		ReadShape(from, texel, p);
		ScatterTop top;
		if (tufted) {
			top = ScatterBlade(p, foot, along * p.Spacing, normal, tall, more.z, h, gap);
		} else {
			vec2 at = -vec2(dot(along, right), dot(along, ahead)) * p.Spacing;
			vec2 way = ScatterMasked(p.Shape) ? ScatterMaskWay(p, normal, k.N.y, right, ahead, fract(own.x * 7.0 + more.x)) : down;
			top = ScatterShape(from, p, at, reach, tall, fract(own * 7.0 + more), way, h, gap);
		}
		if (top.Z < 0.0) {
			// What it stands over is in its shade, whether the slice meets it or not.
			if (tufted || scaled || h >= tall * (p.Shape == SHELL_SHAPE_RING ? 0.35 : 0.7)) continue;
			float dark = 0.5 * (1.0 - smoothstep(reach * 0.35, reach * 1.45, far));
			if (dark <= over) continue;
			over = dark;
			overLeast = more.y / p.Density;
			overRoot = (foot + along * p.Spacing) / size;
			overIn = p.In;
			overNeeds = p.Needs;
			continue;
		}
		if (top.Z <= best) continue;

		// Something covers this place. Whether it grows there is asked at its root.
		float there = 1.0;
		if (p.In >= 0) {
			ReadBiomes(from, biomes, p.Needs, corners, (foot + along * p.Spacing) / size, up, root, laid);
			there = root[p.In];
		}
		if (more.y > p.Density * there) continue;
		if (p.Gather > 0.0) {
			float group = LookNoise((cells + along) * 0.31 + 5.0);
			if (more.y > p.Density * there * mix(1.0, smoothstep(0.45, 0.62, group), p.Gather)) continue;
		}
		// Tufts at the edge of their place are low, and then gone.
		if (tufted && h > tall * mix(0.45, 1.0, there)) continue;
		if (!ScatterWear(from, pictures, pictured, p, top, k.Pixel, tufted ? tall : reach, more.z, along, right, ahead, made)) continue;
		best = top.Z;
		speck = p.Picture > 0 && pictured ? vec4(0.0) : top.Speck;
		other = top.Other;
	}
	if (over > 0.0 && (made.Hit || skin)) {
		bool grows = true;
		if (overIn >= 0) {
			ReadBiomes(from, biomes, overNeeds, corners, overRoot, up, root, laid);
			grows = overLeast <= root[overIn];
		}
		if (grows) shade *= 1.0 - over;
	}
	made.Colour = ScatterSpeckled(made.Colour, speck, other);
	made.Open *= mix(1.0, max(shade, 0.15), head.w);
	return made;
}
