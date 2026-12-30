// The woods of a round body past the last tree that stands: first as crowns in a shell over the
// ground, `terrain-woods.frag`, and from further off as their colour on the ground itself.
//
// Both ask `WoodAt` how much of a place lies under crowns, from the table and the pattern of
// `scene::FarWoods`, by which the trees near by stand as well.
//
// Include after `terrain-weights.glsl` and what gives `CoverTo` and `CoverMetres`, with what
// `terrain-woods-table.glsl` wants.
#include "terrain-woods-table.glsl"

// How a crown stands in its square of the lattice: as a share of that, the least radius and how
// much more some have. With every square taken this much of the ground is covered.
const float CROWN_LEAST = 0.46, CROWN_MORE = 0.24, CROWN_COVERS = 0.835;
// The top of the lowest crown and of the few that stand over the others, by the height of the wood.
const float CROWN_TOPS = 0.82, CROWN_GIANT = WOOD_GIANT;
const int CROWN_STEPS = 9;
// How wide it is under its boughs, by its radius.
const float CROWN_STEM = 0.3;
// How deep the crown of a tree on open land is, by that of one in a wood.
const float CROWN_FLAT = 0.5;
// How wide a crown looks: its boughs reach further than its leaves close.
const float CROWN_SHOWS = 0.62, CROWN_SHOWS_ALONE = 0.44;
// How much of the ground whole crowns hide where boughs lie over all of it.
const float CROWN_CLOSES = 0.53;
// And how much more where they stand under each other in storeys.
const float CROWN_CLOSES_HIGH = 0.25;
// The same for a copse, which one sees from its side all round.
const float CROWN_CLOSES_COPSE = 0.62;
// How much of the cover of copses stands between them, tree by tree.
const float WOOD_STRAYS = 0.25;
// The light on the top of a crown and at its foot.
const float CROWN_LIT = 1.75, CROWN_DARK = 1.2;
// How bright a wood is beside an even cover of its colour, for the shade its crowns cast on each other.
const float WOOD_SHADE = 1.15, WOOD_SHADE_CONES = 1.05;
// Leaves let some light through, which comes out warmer. Needles do so less.
const vec3 WOOD_LEAVES = vec3(1.22, 1.13, 1.05), WOOD_NEEDLES = vec3(1.3, 1.25, 1.2);
// How bright a high wood is beside a low one, whose crowns stand less in each other's shade.
const float WOOD_HIGH = 0.74;
// The shares of `terrainWoods.Eye.y` between which the crowns grow up under the last trees.
const float WOOD_GROWS = 0.55, WOOD_GROWN = 0.97;

struct WoodStand {
	// The share of the ground under crowns, and that of the place and its copses if all were wood.
	float Cover;
	float Height;
	float Width;
	// How much of the crowns are cones.
	float Pointed;
	vec3 Colour;
	// How much of it are its darker trees, their colour and that of the lighter ones.
	float Dark;
	vec3 Darker;
	vec3 Lighter;
	// How much of the darker and of the lighter ones are cones.
	vec2 Cones;
	// How far trees are from the colour of those as dark as they are, as a share.
	vec3 Spread;
	// Whether it is a glade in a forest.
	float Glade;
	// How much of it is trees that each stand alone on open land, whose crowns are flat and full of holes.
	float Airy;
	// Whether it stands in copses and not in a forest.
	float Copse;
	// The part of the land that lies under woods.
	float Part;
};
const WoodStand WOOD_NONE = WoodStand(0.0, 0.0, 1.0, 0.0, vec3(0.0), 0.0, vec3(0.0), vec3(0.0), vec2(0.0), vec3(0.0), 0.0, 0.0, 0.0, 0.0);

// Metres from the middle of the body, too large to tell one metre from the next, and read that much smaller for a
// noise that repeats as much later.
const float WOOD_WIDER = 8.0;
vec3 WoodWide(vec3 at) {
	return (TerrainUp(at) * TERRAIN_BODY(TerrainBodyAt(at)).w + terrainWoods.Shift.xyz) / WOOD_WIDER;
}

// `scene::WoodedAt`. Where a pixel is too wide for the copses, the share of the land they cover.
const float WOOD_EDGES[11] = float[11](0.1809, 0.2895, 0.3587, 0.4112, 0.457, 0.5001, 0.5431, 0.5885, 0.6403, 0.7093, 0.8193);
const float WOOD_TENTHS[11] = float[11](0.16, 0.295, 0.3624, 0.413, 0.457, 0.5, 0.543, 0.587, 0.6376, 0.705, 0.84);
// @param foot Metres from the middle of the body at its zero height, as `TerrainPlaceOf` counts them.
// @param wide What `WoodWide` gives.
float WoodedAt(float part, vec3 foot, vec3 wide, float width) {
	if (part >= 0.999) return 1.0;
	if (part <= 0.001) return 0.0;
	foot += terrainWoods.Shift.xyz;
	float noise = TerrainNoise(wide, 16384.0 / WOOD_WIDER, width / WOOD_WIDER) * 0.65 + TerrainNoise(foot, 2048.0, width) * 0.35, tract = 1.0;
	for (int tenth = 1; tenth < 11; ++tenth)
		if (noise < WOOD_TENTHS[tenth]) {
			tract = max((float(tenth) - 1.0 + (noise - WOOD_TENTHS[tenth - 1]) / (WOOD_TENTHS[tenth] - WOOD_TENTHS[tenth - 1])) * 0.1, 0.0);
			break;
		}
	float open = 1.0 - part;
	part = mix(
		part + (2.0 * tract - 1.0) * min(part, open), clamp(tract / open - 0.5, 0.0, 1.0), clamp(part * 2.5 - 0.75, 0.0, 1.0)
	);
	float shown = 1.0 - smoothstep(0.25, 0.75, width / 64.0);
	if (shown <= 0.0) return part;
	float tenth = clamp(1.0 - part, 0.0, 1.0) * 10.0;
	int below = min(int(tenth), 9);
	float edge = mix(WOOD_EDGES[below], WOOD_EDGES[below + 1], tenth - float(below));
	noise = TerrainNoise(foot, 64.0, 0.0) * 0.65 + TerrainNoise(foot, 32.0, 0.0) * 0.35;
	return mix(part, smoothstep(-0.07, 0.07, noise - edge), shown);
}

// `scene::GroupedAt`.
float WoodGrouped(float cover, vec3 foot, float width) {
	float room = 1.0 - smoothstep(0.35, 0.55, cover);
	if (room <= 0.0 || width > 96.0) return 1.0;
	foot += terrainWoods.Shift.xyz + 4096.0;
	float noise = TerrainNoise(foot, 128.0, width) * 0.65 + TerrainNoise(foot, 64.0, width) * 0.35;
	return 1.0 + (1.8 * smoothstep(0.36, 0.64, noise) - 0.9) * room;
}

// @param level As `TerrainLevel` gives it.
// @param way   From the eye, for who asks from `shell` metres over the ground: then it is the place where the way comes
//              down to the crowns.
WoodStand WoodAt(vec3 at, float level, float width, vec3 way, float shell) {
	if (terrainWoods.Eye.y <= 0.0) return WOOD_NONE;
	float height = TerrainHeight(at), over = height - TERRAIN_AIR(TerrainBodyAt(at)).y;
	bool sea = terrainWoods.Shift.w > 0.5;
	float roots = WoodRoots(level) * (sea ? smoothstep(0.2, 1.0, over) : 1.0);
	if (roots <= 0.0) return WOOD_NONE;
	vec3 seek = WoodSeek(TerrainClimateAt(at, height, width), over);
	vec4 stands = WoodPage(seek, 0.0);
	if (stands.x < 0.004) return WOOD_NONE;
	vec4 looks = WoodPage(seek, 1.0);
	vec3 up = TerrainUp(at), foot = TerrainPlaceOf(at) - up * height;
	float falls = max(-dot(way, up), 0.04);
	vec3 on = (way + up * falls) / falls, wide = WoodWide(at);
	float tall = shell > 0.0 ? WOOD_TALLEST * stands.w : 0.0;
	float wooded = WoodedAt(stands.z, foot + on * max(shell - 0.7 * tall, 0.0), wide, width);
	// The front of a copse is seen down to the feet of its first trees.
	if (tall > 0.0 && wooded < 0.9) wooded = max(wooded, WoodedAt(stands.z, foot + on * max(shell - 0.2 * tall, 0.0), wide, width));
	WoodStand wood;
	// Between copses the ground is that of open land already.
	wood.Glade = min((1.0 - wooded) * 8.0, 1.0) * smoothstep(0.3, 0.7, stands.z);
	wood.Copse = 1.0 - smoothstep(0.2, 0.5, stands.z);
	wood.Part = stands.z;
	float open = max(stands.y, stands.x * WOOD_STRAYS * wood.Copse);
	wood.Cover = mix(open, stands.x, wooded);
	// Trees by themselves, all over or as strays, and those of a light wood.
	float alone = clamp((1.0 - wooded + wooded * stands.y / stands.x) * open / max(wood.Cover, 1e-3), 0.0, 1.0);
	wood.Airy = mix(0.65 - 0.65 * smoothstep(0.3, 0.6, stands.x), 1.0 - 0.5 * smoothstep(0.15, 0.6, stands.x) * stands.y / stands.x, alone);
	wood.Cover *= roots * WoodGrouped(stands.x * terrainWoods.Table.w, foot + on * max(shell - 0.5 * tall, 0.0), width);
	wood.Height = stands.w * WOOD_TALLEST;
	wood.Width = max(looks.w * WOOD_WIDEST, 2.0);
	vec4 kinds = WoodPage(seek, 2.0), dark = WoodPage(seek, 3.0);
	wood.Spread = kinds.zww;
	wood.Cones = kinds.xy;
	wood.Dark = dark.w;
	wood.Pointed = mix(kinds.y, kinds.x, dark.w);
	// What the dark ones leave of the mean.
	vec3 all = looks.rgb * looks.rgb, darker = dark.rgb * dark.rgb;
	vec3 lighter = dark.w < 0.95 ? max(all - darker * dark.w, 0.0) / (1.0 - dark.w) : all;
	float shade = mix(1.0, WOOD_HIGH, smoothstep(12.0, 27.0, wood.Height)) * (1.0 - 0.2 * wood.Copse * (1.0 - wood.Airy));
	wood.Darker = darker * mix(WOOD_LEAVES, WOOD_NEEDLES, kinds.x) * shade;
	wood.Lighter = lighter * mix(WOOD_LEAVES, WOOD_NEEDLES, kinds.y) * shade;
	wood.Colour = mix(wood.Lighter, wood.Darker, wood.Dark);
	return wood;
}

// The share of the ground that crowns hide from above, whose boughs would cover `Cover` of it side by side. In a
// wood they lie over each other and let some ground through. On open land there are as many as trees stand there.
float WoodClosed(WoodStand wood) {
	return mix(
		mix(CROWN_CLOSES, CROWN_CLOSES_COPSE, wood.Copse) * (1.0 - exp(-2.3 * wood.Cover)) + CROWN_CLOSES_HIGH * smoothstep(0.7, 1.0, wood.Cover),
		CROWN_SHOWS_ALONE * CROWN_SHOWS_ALONE * wood.Cover, wood.Airy
	);
}

// Groves of one kind of tree, some 200 m wide: -1 for the darkest to 1, and 0 where a pixel holds many.
float WoodGrove(vec2 on, float pixel) {
	float grove = TerrainNoise(on + 97.0, 256.0, pixel) * 0.35 + TerrainNoise(on, 128.0, pixel) * 0.4 +
		TerrainNoise(on + 211.0, 64.0, pixel) * 0.25;
	return clamp((grove - 0.5) * 5.0, -1.0, 1.0);
}

// How much of a very place are its darker trees. They stand in groves of their own.
//
// @param on Metres on the tile's plane.
void WoodKind(inout WoodStand wood, vec2 on, float pixel) {
	if (wood.Dark < 0.02 || wood.Dark > 0.98) return;
	wood.Dark = mix(
		smoothstep(-0.42, 0.42, wood.Dark - 0.5 - 0.5 * WoodGrove(on, pixel)), wood.Dark, smoothstep(12.0, 48.0, pixel)
	);
	wood.Pointed = mix(wood.Cones.y, wood.Cones.x, wood.Dark);
	wood.Colour = mix(wood.Lighter, wood.Darker, wood.Dark);
}

// How many of the crowns at a place stand in the shell, and how many are left to the ground.
float WoodCrowned(WoodStand wood, float away) {
	if (terrainWoods.Eye.z <= 0.0) return 0.0;
	return smoothstep(terrainWoods.Eye.y * WOOD_GROWS, terrainWoods.Eye.y * WOOD_GROWN, away) *
		(1.0 - smoothstep(terrainWoods.Eye.z * 0.6, terrainWoods.Eye.z, away)) *
		smoothstep(0.3, 0.7, wood.Width * terrainWoods.Eye.x / away);
}

// What a wood is seen to cover of the ground from one side: more than from above, as its crowns hide
// what is between them.
float WoodHides(WoodStand wood, float facing) {
	float slant = sqrt(max(1.0 - facing * facing, 0.0)) / max(facing, 0.05);
	return 1.0 - pow(1.0 - WoodClosed(wood), 1.0 + 0.35 * min(slant, 12.0) * wood.Height / wood.Width);
}

// No wood is one green: stands some hundred metres wide lean to yellow or to blue, and from far off some
// tracts of it are darker than others. The trees near by know nothing of those, so near them there are none.
vec3 WoodGreens(vec3 at, float away, float width) {
	vec3 foot = TerrainPlaceOf(at), wide = WoodWide(at);
	float far = smoothstep(1.0, 8.0, away / terrainWoods.Eye.y);
	float tone = TerrainNoise(foot + 1024.0, 1024.0, width) * 0.35 + TerrainNoise(wide + 640.0, 512.0, width / WOOD_WIDER) * 0.35 +
		TerrainNoise(wide + 4096.0, 2048.0, width / WOOD_WIDER) * 0.3;
	tone = clamp((tone - 0.5) * 2.2, -0.5, 0.5);
	return mix(vec3(1.0), mix(vec3(1.16, 1.05, 0.84), vec3(0.84, 0.95, 1.16), TerrainNoise(foot + 4096.0, 256.0, width)) *
		mix(vec3(1.0), vec3(1.25, 1.08, 0.9), tone) * exp2(0.9 * tone), far);
}

struct WoodCrown {
	// Metres along the way from the top of the shell, or below zero for none.
	float Along;
	vec3 Normal;
	// 0 at the top of the crown to 1 at its foot.
	float Down;
	// Its own number.
	float Luck;
	// How much of what sets it apart from the next one still shows: less where it stands for several.
	float Alone;
};

// The first crown that a way meets, in the axes of a tile.
//
// Crowns stand one in a square of a lattice, whose rows are off by half a square and which none stands
// in the middle of, on the slope the ground has at the
// place. A round one is half a ball and a cone runs to a point; what is between is one formula.
//
// @param from   The ground right under where the way enters the shell, metres on the tile's plane.
// @param way    From the eye.
// @param normal Of the ground.
// @param bend   How the ground falls away under the way, one over the metres of its round. Over a ridge the way comes
//               out again on the other side, and no crown stands there.
// @param pixel  How many metres a pixel is wide.
WoodCrown WoodCrownAlong(vec2 from, vec3 way, vec3 normal, float bend, float shell, WoodStand wood, float grown, float pixel) {
	WoodCrown found = WoodCrown(-1.0, normal, 1.0, 0.5, 1.0);
	vec2 lean = -normal.xz / max(normal.y, 0.2);
	float falls = dot(lean, way.xz) - way.y;
	if (falls <= 1e-3) return found;
	// One size of squares for a stretch of wood, and wider ones where a pixel would hold several crowns.
	float own = wood.Width * mix(CROWN_SHOWS, CROWN_SHOWS_ALONE, wood.Airy) / (2.0 * CROWN_LEAST + CROWN_MORE), alone = clamp(own / (pixel * 2.4), 0.0, 1.0);
	float wide = log2(max(own, pixel * 2.4));
	wide = clamp(floor(2.0 * wide + TerrainNoise(from, 64.0, 0.0) - 0.25) * 0.5, 1.0, 10.0);
	// An even count of squares goes round the tile's repeat.
	int around = 2 * int(32768.0 / exp2(wide) + 0.5);
	float cell = 65536.0 / float(around);
	float tall = wood.Height, deep = clamp(tall * mix(0.7, 0.8, wood.Pointed), 1.0, cell * mix(0.9, 4.5, wood.Pointed)) * mix(1.0, CROWN_FLAT, wood.Airy);
	float stride = 1.2 * cell / max(length(way.xz), 1e-3), lowest = CROWN_TOPS * tall - deep;
	// Of the way: from where it comes under the tops until it is past the lowest foot. One that runs level
	// starts at the tops of most crowns, or its steps would end over them.
	float top = min(CROWN_GIANT * tall, CROWN_TOPS * tall + float(CROWN_STEPS) * stride * falls);
	float flat2 = max(dot(way.xz, way.xz), 1e-6);
	bend *= flat2;
	float misses = falls * falls - 2.0 * bend * max(shell - top, 0.0);
	if (misses < 0.0) return found;
	float start = 2.0 * max(shell - top, 0.0) / (falls + sqrt(misses)), deepest = shell;
	float leaves = falls * falls - 2.0 * bend * (shell - max(lowest, 0.0));
	float stop = 2.0 * deepest / (falls + sqrt(max(falls * falls - 2.0 * bend * deepest, 0.0)));
	int steps = int(min(ceil((stop - start) / stride), float(CROWN_STEPS)));
	// One that stands for several has some of the ground between them in its colour.
	float closed = WoodClosed(wood), taken = min(closed / CROWN_COVERS, 1.0);
	taken = mix(mix(taken, 1.0, smoothstep(0.28, 0.42, closed)), taken, alone);
	float nearest = 1e9, stout = CROWN_STEM * mix(1.0, CROWN_FLAT, wood.Airy);
	for (int stage = 0; stage <= steps; ++stage) {
		bool met = nearest < 1e8;
		vec2 here = from + way.xz * min(start + stride * float(stage), stop);
		int row = int(floor(here.y / cell - 0.5));
		for (int index = 0; index < 4; ++index) {
			float aside = 0.5 * float(row + (index >> 1) & 1);
			ivec2 at = ivec2(int(floor(here.x / cell - 0.5 - aside)) + (index & 1), row + (index >> 1)), tile = (at + around) % around;
			uint n = uint(tile.x) * 1597334677u ^ uint(tile.y) * 3812015801u;
			n = (n ^ (n >> 15)) * 2246822519u;
			n ^= n >> 13;
			uint m = n * 2654435769u;
			if (float(m >> 16) / 65535.0 >= taken) continue;
			// One after the other they grow up out of the ground.
			float risen = clamp(grown * 5.0 - 4.0 * float(m & 0xFFFFu) / 65535.0, 0.0, 1.0);
			if (risen <= 0.0) continue;
			vec4 luck = vec4(uvec4(n, n >> 8, n >> 16, n >> 24) & 255u) / 255.0;
			float radius = cell * (CROWN_LEAST + CROWN_MORE * luck.z) * risen;
			vec2 stem = (vec2(at) + vec2(0.5 + aside, 0.5) + (luck.xy - 0.5) * 0.7) * cell - from;
			// How far the top lies under the start of the way.
			float tops = luck.w > 0.95 ? CROWN_GIANT : CROWN_TOPS + 0.3 * luck.w;
			float ahead = dot(stem, way.xz);
			float under = shell - dot(lean, stem) - tall * tops * risen + 0.5 * bend * ahead * ahead / (flat2 * flat2);
			// A crown is as wide as the root of `ball * d + cone * d * d`, `d` metres under its top.
			float middle = deep * 0.6, sharp = clamp(wood.Pointed * 1.6 - 0.6 * luck.y, 0.0, 1.0);
			float ball = radius * radius * 2.0 / middle * (1.0 - sharp);
			float cone = radius * radius * (sharp / (deep * deep) - (1.0 - sharp) / (middle * middle));
			float a = dot(way.xz, way.xz) - cone * way.y * way.y;
			float b = -dot(way.xz, stem) + 0.5 * ball * way.y - cone * under * way.y;
			float c = dot(stem, stem) + ball * under - cone * under * under;
			float root = b * b - a * c;
			// The stem and what grows round it, or one would see the sky under the crowns of a ridge.
			float beside = ahead / flat2, foot = -beside * way.y - under;
			vec2 off = beside * way.xz - stem;
			if (beside > 0.0 && beside < nearest && foot > 0.5 * deep && foot < tall * tops * risen &&
				dot(off, off) < stout * stout * radius * radius) {
				nearest = beside;
				found = WoodCrown(beside, normalize(vec3(off.x, 0.0, off.y) - 0.5 * way), 1.0, luck.x, alone);
			}
			if (root <= 0.0) continue;
			root = sqrt(root);
			float one = (-b - root) / a, two = (-b + root) / a;
			for (int side = 0; side < 2; ++side) {
				float along = side == 0 ? min(one, two) : max(one, two), down = -along * way.y - under;
				if (along <= 0.0 || down <= 0.0 || down >= deep) continue;
				if (along < nearest) {
					nearest = along;
					off = along * way.xz - stem;
					found = WoodCrown(along, normalize(vec3(off.x, 0.5 * ball + cone * down, off.y)), down / deep, luck.x, alone);
				}
				break;
			}
		}
		if (met) return found;
	}
	// Still over the feet of the crowns, so what is seen is some crown further on.
	if (found.Along < 0.0 && leaves > 0.0 && start + stride * float(steps) < stop * 0.98 && taken * grown > 0.5)
		found = WoodCrown(start + stride * float(steps), normalize(normal - 0.6 * way), 0.3, 0.5, alone);
	return found;
}

// How a crown that was found is lit and coloured, for `WriteFoliage`.
//
// @param at    Metres on the tile's plane where the way enters the shell.
// @param slope The normal of the ground.
void WoodCrownLook(WoodCrown crown, WoodStand wood, vec2 at, vec3 way, vec3 slope, float pixel, inout vec3 normal, out vec3 colour, out float light) {
	// Boughs, while they are more than a pixel.
	vec2 on = at + crown.Along * way.xz + vec2(0.7, 0.4) * (crown.Along * way.y);
	vec2 boughs = vec2(TerrainNoise(on, 4.0, pixel), TerrainNoise(on + 311.0, 4.0, pixel)) * 0.6 +
		vec2(TerrainNoise(on + 127.0, 2.0, pixel), TerrainNoise(on + 53.0, 2.0, pixel)) * 0.4 - 0.5;
	// Leaves hand light on to those behind them, so the side away from it is not dark.
	normal = normalize(mix(slope, normal, 0.4 + 0.6 * crown.Alone) + vec3(boughs.x * 2.0, 0.0, boughs.y * 2.0) + (1.1 + 0.2 * wood.Pointed) * slope);
	// From further off groves would be spots all over a wood, so there they come nearer to each other.
	float grove = mix(1.1, 0.35, smoothstep(1.0, 4.0, pixel * terrainWoods.Eye.x / terrainWoods.Eye.y));
	float kind = grove * WoodGrove(on, pixel) + 1.4 * crown.Alone * (crown.Luck - 0.5);
	light = mix(CROWN_LIT, CROWN_DARK, mix(0.4, crown.Down, 0.4 + 0.6 * crown.Alone)) * (1.0 + boughs.x + boughs.y);
	// No two trees and no two stands are as bright as each other.
	float bright = 1.0 + 1.0 * crown.Alone * (fract(crown.Luck * 7.31) - 0.5) + 0.2 * WoodGrove(on.yx + 500.0, pixel);
	vec3 own = mix(wood.Lighter, wood.Darker, mix(wood.Dark, step(fract(crown.Luck * 3.7), wood.Dark), crown.Alone));
	colour = own * bright * max(1.0 + wood.Spread * kind, vec3(0.25)) * mix(0.93, 1.2, light) * mix(0.85, 1.0, crown.Alone);
}

// How much of the sun the trees of a copse keep from the open ground behind it.
//
// @param at As `WoodAt` has it, with the wood it found there.
float WoodShadow(vec3 at, WoodStand wood, float level, float width) {
	const float LONGEST = 3.0, DARKEST = 0.45;
	vec3 up = TerrainUp(at), sun = terrainWoods.Sun.xyz;
	float over = dot(sun, up), part = wood.Part;
	if (over <= 0.05 || part <= 0.001 || part >= 0.999 || width > 32.0) return 0.0;
	vec3 aside = (sun - up * over) / over;
	aside *= min(1.0, LONGEST / max(length(aside), 1e-3));
	vec3 foot = TerrainPlaceOf(at) - up * TerrainHeight(at) + aside * (0.5 * wood.Height);
	return DARKEST * smoothstep(0.0, 0.25, over) * WoodedAt(part, foot, WoodWide(at), width) * WoodRoots(level);
}

// The woods of a place on the ground: whole where no crowns stand in the shell, and the shade
// between them where they do.
struct WoodSeen {
	// The share of a pixel that is wood and hides the ground.
	float Hides;
	// What the ground between is multiplied by. It lies in the shade of the crowns.
	float Floor;
	vec3 Colour;
	vec3 Normal;
	float Glade;
};

// @param on      Metres on the tile's plane.
// @param painted The share of the place that somebody painted, where no wood stands.
WoodSeen WoodSeenOn(vec3 place, vec2 on, vec3 normal, float painted, float shore, float width) {
	WoodSeen seen = WoodSeen(0.0, 1.0, vec3(0.0), normal, 0.0);
	float away = length(place), free = (1.0 - painted) * smoothstep(-0.5, 1.0, shore);
	if (free <= 0.0) return seen;
	float level = TerrainLevel(normal, place);
	WoodStand wood = WoodAt(place, level, width, vec3(0.0), 0.0);
	wood.Cover *= free;
	seen.Glade = wood.Glade;
	if ((wood.Cover <= 0.0 && wood.Part <= 0.001) || away < terrainWoods.Eye.y * WOOD_GROWS) return seen;
	vec3 way = place / away;
	float crowned = WoodCrowned(wood, away), stood = away < terrainWoods.Eye.y ? crowned : 1.0;
	seen.Hides = WoodHides(wood, -dot(way, normal)) * (stood - crowned);
	seen.Floor = mix(1.0, 0.6, wood.Cover * stood);
	if (crowned > 0.0) seen.Floor = min(seen.Floor, 1.0 - WoodShadow(place, wood, level, width) * crowned);
	WoodKind(wood, on, width);
	// The groves and the grain that the crowns have as well, and fade in with.
	float grain = 0.2 * WoodGrove(on.yx + 500.0, width) + 0.5 * (TerrainNoise(on, 32.0, width) + TerrainNoise(on, 16.0, width) - 1.0);
	seen.Colour = wood.Colour * (1.0 + grain) * max(1.0 + 0.35 * wood.Spread * WoodGrove(on, width), vec3(0.25)) *
		WoodGreens(place, away, width) * mix(WOOD_SHADE, WOOD_SHADE_CONES, wood.Pointed);
	seen.Normal = normalize(normal + 0.6 * TerrainUp(place) - 0.65 * way);
	return seen;
}

// Wood over what else lies there.
//
// @param surface What the ground is without it. Not read where `Hides` is whole.
TerrainSurface WoodOver(WoodSeen seen, TerrainSurface surface) {
	surface.Colour = mix(surface.Colour * seen.Floor, seen.Colour, seen.Hides);
	surface.Roughness = mix(surface.Roughness, 0.9, seen.Hides);
	surface.Normal = normalize(mix(surface.Normal, seen.Normal, seen.Hides));
	surface.Openness = mix(surface.Openness * seen.Floor, 0.9, seen.Hides);
	surface.Dullness *= 1.0 - seen.Hides;
	surface.Scatter.Bleed *= 1.0 - seen.Hides;
	surface.Scatter.Spark *= 1.0 - seen.Hides;
	return surface;
}
