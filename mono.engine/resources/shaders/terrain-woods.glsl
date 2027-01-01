// The woods of a round body past the last tree that stands: first as crowns in a shell over the
// ground, `terrain-woods.frag`, and from further off as their colour on the ground itself.
//
// Both ask `WoodAt` how much of a place lies under crowns, from the table and the pattern of
// `scene::FarWoods`, by which the trees near by stand as well.
//
// Include after `terrain-weights.glsl` and what gives `CoverTo`, `CoverMetres` and `TerrainFromEye`, with what
// `terrain-woods-table.glsl` wants.
#include "terrain-woods-table.glsl"
#ifdef TERRAIN_WOODS_WITHIN
#define WOOD_SIGHT(place) TerrainFromEye(place)
#else
#define WOOD_SIGHT(place) (place)
#endif

// How a crown stands in its square of the lattice: as a share of that, the least radius and how
// much more some have. With every square taken this much of the ground is covered.
const float CROWN_LEAST = 0.46, CROWN_MORE = 0.24, CROWN_COVERS = 0.835;
// The top of the lowest crown and of the few that stand over the others, by the height of the wood.
const float CROWN_TOPS = 0.82, CROWN_GIANT = WOOD_GIANT;
const int CROWN_STEPS = 9;
// How wide it is under its boughs, by its radius.
const float CROWN_STEM = 0.3;
// How deep the crown of a tree on open land is, by that of one in a wood. Cones are no flatter there.
const float CROWN_FLAT = 0.5;
// How much of the ground behind it such a cone hides for who looks along the land.
const float CROWN_UPRIGHT = 1.7;
// Pixels of height at which the last crown has melted into the paint.
const float CROWN_MELTS = 1.2;
// How wide a crown looks: its boughs reach further than its leaves close.
const float CROWN_SHOWS = 0.62, CROWN_SHOWS_ALONE = 0.44;
// How much darker a closed wood is for who looks along it, as crowns and as paint: more of what one sees are the shaded
// sides under the tops. Low cones stand far enough apart for the sun, and show more of it that way.
const float CROWN_SIDES = 0.18, WOOD_SIDES = 0.15;
// How bright the crown of a tree on open land is beside one in a wood.
const float CROWN_OPEN = 1.04, CROWN_OPEN_CONES = 1.05;
// How much of the ground whole crowns hide where boughs lie over all of it.
const float CROWN_CLOSES = 0.53;
// And how much more where they stand under each other in storeys.
const float CROWN_CLOSES_HIGH = 0.25;
// The same for a copse, which one sees from its side all round.
const float CROWN_CLOSES_COPSE = 0.62;
// The light on the top of a crown and at its foot.
const float CROWN_LIT = 1.75, CROWN_DARK = 1.2;
// The light at the foot of one in a closed forest, where the others keep the sun out.
const float CROWN_DARK_CLOSED = 0.55;
// How bright a wood is beside an even cover of its colour, for the shade its crowns cast on each other.
const float WOOD_SHADE = 1.08, WOOD_SHADE_CONES = 1.2;
// How bright the crowns are beside the colour that the table tells, which has the shade in them already.
const vec3 WOOD_LEAVES = vec3(1.10, 1.03, 0.88), WOOD_NEEDLES = vec3(0.47, 0.49, 0.62);
// How bright a high wood is beside a low one, whose crowns stand less in each other's shade.
const float WOOD_HIGH = 0.74;
// All these were measured with a `CrownShade` of 0.45. With another a crown is darker or lighter, the more the wider it
// is: by the first for each metre, less and less by the second, whose power at 0.45 is the third.
const vec3 WOOD_DARKENS = vec3(0.048, 2.4, 0.34);
// The shares of `terrainWoods.Eye.y` between which the crowns grow up under the last trees.
const float WOOD_GROWS = 0.55, WOOD_GROWN = 0.97;

struct WoodStand {
	// The share of the ground under crowns, and that of the place and its copses if all were wood.
	float Cover;
	float Height;
	float Width;
	// How much of the crowns are cones, and of those that stand alone in the country round.
	float Pointed;
	float Lone;
	vec3 Colour;
	// How bright it is beside its leaves, and which of the groves it is, `scene::GroveAt`.
	float Shade;
	float Grove;
	// Whether it is a glade in a forest.
	float Glade;
	// How much of it is trees that each stand alone on open land, whose crowns are flat and full of holes.
	float Airy;
	// Whether it stands in copses and not in a forest.
	float Copse;
	// The part of the land that lies under woods.
	float Part;
	// How much of it are trees of steep land, whatever the grove.
	float Steep;
};
const WoodStand WOOD_NONE = WoodStand(0.0, 0.0, 1.0, 0.0, 0.0, vec3(0.0), 1.0, 0.5, 0.0, 0.0, 0.0, 0.0, 0.0);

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

// `scene::GroupedAt`: for trees of open land, and in y for those of a wood that covers so much.
vec2 WoodGrouped(float cover, vec3 foot, float width) {
	if (width > 96.0) return vec2(1.0);
	foot += terrainWoods.Shift.xyz + 4096.0;
	float noise = TerrainNoise(foot, 128.0, width) * 0.65 + TerrainNoise(foot, 64.0, width) * 0.35;
	return 1.0 + (1.8 * smoothstep(0.36, 0.64, noise) - 0.9) * vec2(1.0, 1.0 - smoothstep(0.35, 0.55, cover));
}

uint WoodHash(ivec2 at) {
	uint n = uint(at.x) * 1597334677u ^ uint(at.y) * 3812015801u;
	n = (n ^ (n >> 15)) * 2246822519u;
	return n ^ (n >> 13);
}
// Three noises for the cost of one, from -0.5 to 0.5.
vec3 WoodBend(vec3 place, float metres) {
	vec3 at = place / metres, whole = floor(at), part = at - whole, bend = vec3(-0.5);
	part = part * part * (3.0 - 2.0 * part);
	int mask = int(65536.0 / metres) - 1;
	ivec3 low = ivec3(whole);
	for (int corner = 0; corner < 8; ++corner) {
		ivec3 over = ivec3(corner & 1, (corner >> 1) & 1, corner >> 2), here = (low + over) & mask;
		vec3 weights = mix(1.0 - part, part, vec3(over));
		uint n = WoodHash(here.xy + here.z * ivec2(7919, 104729));
		bend += weights.x * weights.y * weights.z * vec3(uvec3(n, n >> 10, n >> 20) & 1023u) / 1023.0;
	}
	return bend;
}

// `scene::GroveAt`, and how much of the row of trees one grove holds and how many of its trees are strays.
const float WOOD_GROVE = 0.25, WOOD_GROVE_STRAYS = 0.08;
float WoodGroveAt(vec3 foot) {
	foot += terrainWoods.Shift.xyz + 14336.0;
	ivec3 cube = ivec3(floor((foot + 128.0 * WoodBend(foot, 64.0)) / 128.0)) & 511;
	return float(WoodHash(cube.xy + cube.z * ivec2(7919, 104729)) & 0xFFFFu) / 65535.0;
}

// What `WoodAt` found out on its way, for the low plants of the same place: where in the table it is, and how
// well plants root there.
vec3 woodSought = vec3(0.0), woodFoot = vec3(0.0);
float woodRooted = 0.0;
// How much of a full stand is there of what grows on dry land, and of what grows at the edge of the sea.
float woodDry = 1.0, woodEdge = 0.0;
// How much of what grows by the water stands there, `PlanetWoods::StrandAt`, and how far a place is out on the bare
// sand of a desert, `OpenSand` of `Placement.cpp`.
float woodStrand = 1.0, woodSand = 0.0;
// How much of the shrubs there gather in bushes.
float woodBushes = 0.0;

// `scene::ThicketAt`, and the mean of it.
const float WOOD_THICKETS = 0.5;
float WoodThicket(vec3 foot, float width) {
	foot += terrainWoods.Shift.xyz + 9216.0;
	float noise = TerrainNoise(foot, 64.0, width) * 0.6 + TerrainNoise(foot, 16.0, width) * 0.4;
	return mix(smoothstep(0.44, 0.56, noise), WOOD_THICKETS, smoothstep(4.0, 24.0, width));
}

// Metres over the sea between which reeds and sedge begin, and between which they end.
const vec4 WOOD_REEDS = vec4(-0.8, -0.5, 0.4, 1.0);

// The kind of tree at one point of the row of all trees of the place that `WoodAt` was asked for, whose ends are
// folded back: the root of its colour, and how many are cones.
vec4 WoodKindAt(float at) {
	at = 1.0 - abs(1.0 - abs(at));
	return WoodPage(woodSought, 2.0 + min(floor(at * WOOD_KINDS), WOOD_KINDS - 1.0));
}
// The kind of one tree in a grove, as `scene::GroveShare` tells how many there are of each.
//
// @param one   Its number, and in `stray` another, from 0 to 1.
vec4 WoodTreeAt(float grove, float one, float stray) {
	return WoodKindAt(stray < WOOD_GROVE_STRAYS ? stray / WOOD_GROVE_STRAYS : grove + WOOD_GROVE * (one - 0.5));
}
vec3 WoodLeaves(vec4 kind) {
	return kind.rgb * kind.rgb * mix(WOOD_LEAVES, WOOD_NEEDLES, kind.w);
}

// How much is left of the plants round the places that somebody cleared. One that is narrower than a pixel takes no more
// of it than its share.
//
// @param place From the anchor, on the ground or over it.
float WoodLeft(vec3 place, vec3 up, float width) {
	float left = 1.0;
	for (int index = 0; index < int(terrainWoods.Low.w); ++index) {
		vec4 cleared = terrainWoods.Cleared[index];
		vec3 off = place - cleared.xyz;
		// Over the ground, for that is not level, and not on the other side of the body.
		off -= up * clamp(dot(off, up), -64.0, 64.0);
		float edge = 1.5 + 0.7 * width;
		left *= smoothstep(cleared.w - edge, cleared.w + edge, length(off));
	}
	return left;
}

// @param level As `TerrainLevel` gives it.
// @param way   From the eye, for who asks from `shell` metres over the ground: then it is the place where the way comes
//              down to the crowns. Who asks from below zero is told of glades alone.
WoodStand WoodAt(vec3 at, float level, float width, vec3 way, float shell) {
	if (terrainWoods.Eye.y <= 0.0) return WOOD_NONE;
	int body = TerrainBodyAt(at);
	float height = TerrainHeight(at), over = height - TERRAIN_AIR(body).y, of = WoodsOf(body), roots = WoodRoots(level);
	bool sea = WoodSea(of);
	woodRooted = 0.0;
	if (of < 0.0 || roots <= 0.0 || (sea && over < WOOD_REEDS.x)) return WOOD_NONE;
	vec3 seek = WoodSeek(of, TerrainClimateAt(at, height, width), over);
	woodSought = seek;
	woodFoot = TerrainPlaceOf(at) - TerrainUp(at) * height;
	vec4 stands = WoodPage(seek, 0.0), bare = WoodPage(seek, WOOD_LOW + 4.0);
	woodStrand = 1.0;
	woodSand = 0.0;
	woodBushes = bare.z;
	if (bare.x + bare.y > 0.004) {
		// Told from the whole body, since these maps are drawn larger.
		vec3 whole = TerrainUp(at) * TERRAIN_BODY(body).w;
		float beach = min(2.0 * bare.y, 1.0) * (1.0 - smoothstep(1.5, 3.5, over));
		if (beach > 0.0) woodStrand = 1.0 - beach * (1.0 - WoodThicket(whole * 0.25, width * 0.25));
		if (bare.x > 0.0) woodSand = bare.x * (1.0 - WoodThicket(whole * 0.125, width * 0.125));
	}
	woodDry = sea ? smoothstep(0.2, 1.0, over) : 1.0;
	woodEdge = sea ? smoothstep(WOOD_REEDS.x, WOOD_REEDS.y, over) * (1.0 - smoothstep(WOOD_REEDS.z, WOOD_REEDS.w, over)) : 0.0;
	vec3 up = TerrainUp(at);
	float left = WoodLeft(at, up, width);
	woodRooted = LowRoots(level) * left;
	roots *= woodDry;
	if (stands.x < 0.004 || roots <= 0.0) return WOOD_NONE;
	vec4 looks = WoodPage(seek, 1.0);
	vec3 foot = woodFoot;
	float falls = max(-dot(way, up), 0.04);
	vec3 on = (way + up * falls) / falls, wide = WoodWide(at);
	float tall = shell > 0.0 ? WOOD_TALLEST * stands.w : 0.0;
	float wooded = WoodedAt(stands.z, foot + on * max(shell - 0.7 * tall, 0.0), wide, width);
	// The front of a copse is seen down to the feet of its first trees.
	if (tall > 0.0 && wooded < 0.9) wooded = max(wooded, WoodedAt(stands.z, foot + on * max(shell - 0.2 * tall, 0.0), wide, width));
	WoodStand wood;
	// Between copses the ground is that of open land already.
	wood.Glade = min((1.0 - wooded) * 8.0, 1.0) * smoothstep(0.3, 0.7, stands.z);
	if (shell < 0.0) {
		float glade = wood.Glade;
		wood = WOOD_NONE;
		wood.Glade = glade;
		return wood;
	}
	wood.Copse = 1.0 - smoothstep(0.2, 0.5, stands.z);
	wood.Part = stands.z;
	float open = stands.y;
	wood.Cover = mix(open, stands.x, wooded);
	// Trees that stand by themselves all over, and those of a light wood.
	float alone = clamp((1.0 - wooded + wooded * stands.y / stands.x) * open / max(wood.Cover, 1e-3), 0.0, 1.0);
	wood.Airy = mix(0.65 - 0.65 * smoothstep(0.3, 0.6, stands.x), 1.0 - 0.5 * smoothstep(0.15, 0.6, stands.x) * stands.y / stands.x, alone);
	vec2 grouped = WoodGrouped(stands.x * terrainWoods.Table.w, foot + on * max(shell - 0.5 * tall, 0.0), width);
	roots *= shell > 0.0 ? WoodLeft(at + on * max(shell - 0.5 * tall, 0.0), up, width) : left;
	wood.Cover = roots * woodStrand * (open * grouped.x + wooded * (stands.x - open) * grouped.y);
	wood.Height = stands.w * WOOD_TALLEST;
	wood.Width = max(looks.w * WOOD_WIDEST, 2.0);
	wood.Pointed = bare.w;
	wood.Lone = wood.Airy * wood.Pointed;
	wood.Shade = mix(1.0, WOOD_HIGH, smoothstep(12.0, 27.0, wood.Height)) * mix(1.0 - 0.21 * wood.Copse, mix(CROWN_OPEN, CROWN_OPEN_CONES, wood.Pointed), wood.Airy) *
		exp(WOOD_DARKENS.x * wood.Width * (exp(-WOOD_DARKENS.y * terrainWoods.Sun.w) - WOOD_DARKENS.z));
	wood.Colour = WoodLeaves(vec4(looks.rgb, wood.Pointed)) * wood.Shade;
	wood.Grove = 0.5;
	// Where many groves share a pixel there is only their mean.
	if (width < 48.0) {
		wood.Grove = WoodGroveAt(foot + on * max(shell - 0.6 * tall, 0.0));
		vec4 kind = 0.5 * (WoodKindAt(wood.Grove - 0.25 * WOOD_GROVE) + WoodKindAt(wood.Grove + 0.25 * WOOD_GROVE));
		float own = (1.0 - WOOD_GROVE_STRAYS) * (1.0 - smoothstep(12.0, 48.0, width));
		wood.Colour = mix(wood.Colour, WoodLeaves(kind) * wood.Shade, own);
		wood.Pointed = mix(wood.Pointed, kind.w, own);
	}
	// Few kinds hold on where it is steep, and no grove tells of them.
	wood.Steep = smoothstep(0.91, 0.76, level);
	if (wood.Steep > 0.0) {
		vec4 kind = WoodPage(seek, WOOD_LOW + 5.0);
		wood.Colour = mix(wood.Colour, WoodLeaves(kind) * wood.Shade, wood.Steep);
		wood.Pointed = mix(wood.Pointed, kind.w, wood.Steep);
	}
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

// Stretches of a wood that are darker or lighter, some 200 m wide: from -1 to 1, and 0 where a pixel holds many.
float WoodGrove(vec2 on, float pixel) {
	float grove = TerrainNoise(on + 97.0, 256.0, pixel) * 0.35 + TerrainNoise(on, 128.0, pixel) * 0.4 +
		TerrainNoise(on + 211.0, 64.0, pixel) * 0.25;
	return clamp((grove - 0.5) * 5.0, -1.0, 1.0);
}

// How deep and how stout its crowns are beside those of a wood.
float WoodFlat(WoodStand wood) {
	return mix(1.0, CROWN_FLAT, wood.Airy * (1.0 - wood.Pointed));
}

// How closed a wood is, by which its crowns keep the sun from each other.
float WoodThick(WoodStand wood) {
	return (1.0 - wood.Copse) * smoothstep(0.3, 0.6, wood.Cover);
}
// How much of it is high cones, whose crowns are so deep that they hide each other's lit sides.
float WoodDeep(WoodStand wood) {
	return wood.Pointed * smoothstep(20.0, 35.0, wood.Height);
}
// Whether one looks along it more than down on it.
float WoodAlong(float facing) {
	return smoothstep(0.5, 0.35, facing);
}

// How far one looks along the land, where one sees into the sides of trees with gaps between them, and how far into the
// dark ones: as much with the sun straight ahead, and nothing with it in one's back.
vec2 WoodAgainst(vec3 way, vec3 up) {
	vec3 along = way - up * dot(way, up), sun = terrainWoods.Sun.xyz;
	sun -= up * dot(sun, up);
	float lying = smoothstep(0.55, 0.25, -dot(way, up));
	return lying * vec2(1.0, 0.5 + 0.5 * dot(along, sun) / max(length(sun) * length(along), 1e-3));
}

// How much darker for who looks along the land is a round crown on open land, and against the sun a wood of high cones,
// with what one sees there of the ground between them.
const float WOOD_AGAINST_OPEN = 0.16, WOOD_AGAINST_DEEP = 0.32, WOOD_UNDER_DEEP = 0.5;
// How much darker the trees of a light wood are against the sun, and cones that stand alone, which are half as dark from
// every other side. Then how much darker such cones make the ground before them, where their shade lies.
const vec3 WOOD_AGAINST = vec3(1.25, 2.6, 2.6);
float WoodFacing(WoodStand wood, vec2 against) {
	float dark = WOOD_AGAINST.x * wood.Airy * wood.Part * against.y + WOOD_AGAINST.y * wood.Lone * 0.5 * (against.x + against.y) +
		WOOD_AGAINST_OPEN * wood.Airy * (1.0 - wood.Pointed) * against.x + WOOD_AGAINST_DEEP * WoodDeep(wood) * WoodThick(wood) * against.y;
	return 1.0 - min(dark, 0.8);
}

// How many of the crowns at a place stand in the shell, and how many are left to the ground.
//
// @param facing How far level ground there faces the eye.
float WoodCrowned(WoodStand wood, float away, float facing) {
	if (terrainWoods.Eye.z <= 0.0) return 0.0;
	// A crown that is seen less than some two pixels high would be a dash.
	float deep = 0.7 * wood.Height * WoodFlat(wood);
	float high = (deep * sqrt(max(1.0 - facing * facing, 0.0)) + wood.Width * max(facing, 0.0)) * terrainWoods.Eye.x / away;
	return smoothstep(terrainWoods.Eye.y * WOOD_GROWS, terrainWoods.Eye.y * WOOD_GROWN, away) *
		(1.0 - smoothstep(terrainWoods.Eye.z * 0.6, terrainWoods.Eye.z, away)) *
		smoothstep(CROWN_MELTS, 2.0 * CROWN_MELTS, high);
}

// What a wood is seen to cover of the ground from one side: more than from above, as its crowns hide
// what is between them.
float WoodHides(WoodStand wood, float facing) {
	float slant = sqrt(max(1.0 - facing * facing, 0.0)) / max(facing, 0.05);
	slant = min(slant, 12.0) * wood.Height / wood.Width;
	return 1.0 - pow(1.0 - WoodClosed(wood), 1.0 + 0.35 * slant) * exp(-CROWN_UPRIGHT * wood.Lone * wood.Cover * slant);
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
// @param reach  How many metres of the way crowns are looked for.
WoodCrown WoodCrownAlong(
	vec2 from, vec3 way, vec3 normal, float bend, float shell, WoodStand wood, float grown, float pixel, float reach
) {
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
	float tall = wood.Height, deep = clamp(tall * mix(0.7, 0.8, wood.Pointed), 1.0, cell * mix(0.9, 4.5, wood.Pointed)) * WoodFlat(wood);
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
	float nearest = reach, stout = CROWN_STEM * WoodFlat(wood);
	for (int stage = 0; stage <= steps; ++stage) {
		bool met = nearest < reach;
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
	if (found.Along < 0.0 && leaves > 0.0 && start + stride * float(steps) < min(stop * 0.98, reach) && taken * grown > 0.5)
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
	normal = normalize(mix(slope, normal, 0.4 + 0.6 * crown.Alone) + vec3(boughs.x * 2.0, 0.0, boughs.y * 2.0) + (1.9 + 0.2 * wood.Pointed) * slope);
	float closed = WoodThick(wood);
	light = mix(CROWN_LIT, mix(CROWN_DARK, CROWN_DARK_CLOSED, closed), mix(0.4, crown.Down, 0.4 + 0.6 * crown.Alone)) * (1.0 + boughs.x + boughs.y);
	// No two trees and no two stands are as bright as each other.
	float bright = 1.0 + 1.0 * crown.Alone * (fract(crown.Luck * 7.31) - 0.5) + 0.2 * WoodGrove(on.yx + 500.0, pixel);
	vec3 own = WoodLeaves(WoodTreeAt(wood.Grove, fract(crown.Luck * 3.7), fract(crown.Luck * 13.3)));
	own = mix(wood.Colour, own * wood.Shade, crown.Alone * (1.0 - wood.Steep));
	// One that stands for several has the gaps between them in it.
	colour = own * bright * mix(0.93, 1.2, light) * mix(mix(0.85, 0.65, closed), 1.0, crown.Alone) *
		(1.0 - CROWN_SIDES * (1.0 - 1.5 * wood.Pointed + 1.5 * WoodDeep(wood)) * closed * WoodAlong(-dot(way, slope)));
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
// @param painted The share of the place that somebody painted, dug or heaped up, where no wood stands.
WoodSeen WoodSeenOn(vec3 place, vec2 on, vec3 normal, float painted, float shore, float width) {
	WoodSeen seen = WoodSeen(0.0, 1.0, vec3(0.0), normal, 0.0);
	vec3 sight = WOOD_SIGHT(place);
	float away = length(sight), free = (1.0 - painted) * smoothstep(-0.5, 1.0, shore);
	if (free <= 0.0) return seen;
	float level = TerrainLevel(normal, place);
	bool trees = away < terrainWoods.Eye.y * WOOD_GROWS;
	WoodStand wood = WoodAt(place, level, width, vec3(0.0), trees ? -1.0 : 0.0);
	wood.Cover *= free;
	seen.Glade = wood.Glade;
	if (trees || (wood.Cover <= 0.0 && wood.Part <= 0.001)) return seen;
	vec3 way = sight / away;
	float crowned = WoodCrowned(wood, away, -dot(way, TerrainUp(place))), stood = away < terrainWoods.Eye.y ? crowned : 1.0;
	seen.Hides = WoodHides(wood, -dot(way, normal)) * (stood - crowned);
	vec2 against = WoodAgainst(way, TerrainUp(place));
	seen.Floor = 1.0 - wood.Cover * stood * (0.4 + WOOD_AGAINST.z * wood.Lone * against.y + WOOD_UNDER_DEEP * WoodDeep(wood) * against.x);
	// What is left tells how the wood looks.
	if (seen.Hides <= 0.0) return seen;
	// The groves and the grain that the crowns have as well, and fade in with.
	float grain = 0.2 * WoodGrove(on.yx + 500.0, width) + 0.5 * (TerrainNoise(on, 32.0, width) + TerrainNoise(on, 16.0, width) - 1.0);
	seen.Colour = wood.Colour * (1.0 + grain) * WoodGreens(place, away, width) * mix(WOOD_SHADE, WOOD_SHADE_CONES, wood.Pointed) *
		(1.0 - WOOD_SIDES * (1.0 - 1.5 * wood.Pointed + 1.5 * WoodDeep(wood)) * WoodThick(wood) * WoodAlong(-dot(way, normal))) * WoodFacing(wood, against);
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
	// What lies in the shade of crowns has no sun to mirror, or a wet floor glints between them.
	surface.Dullness = mix(surface.Dullness, 1.0, clamp(4.2 - 5.0 * seen.Floor, 0.0, 1.0)) * (1.0 - seen.Hides);
	surface.Scatter.Bleed *= 1.0 - seen.Hides;
	surface.Scatter.Spark *= 1.0 - seen.Hides;
	return surface;
}

// Shrubs and ground cover past the last real ones: what the leaves of a place hide of the ground, painted on
// it. Near by each shrub is a blob where the way to the ground runs through it. From further off, where a
// blob is no wider than a pixel, all that is left is how much of the ground they hide.
struct LowSeen {
	float Hides;
	// What the ground between is multiplied by.
	float Floor;
	vec3 Colour;
	vec3 Normal;
};

// The same in two whole numbers, and back.
uvec2 LowKept(LowSeen seen) {
	return uvec2(
		packUnorm4x8(vec4(sqrt(max(seen.Colour, 0.0)), seen.Hides)), packSnorm4x8(vec4(normalize(seen.Normal), seen.Floor))
	);
}
LowSeen LowFrom(uvec2 kept) {
	vec4 leaves = unpackUnorm4x8(kept.x), stands = unpackSnorm4x8(kept.y);
	return LowSeen(leaves.a, stands.w, leaves.rgb * leaves.rgb, stands.xyz);
}

// The shares of its distance at which the first plants of a kind end, for they end by their size.
const float GRASS_ENDS = 0.28, SHRUBS_END = 0.6;
// Metres of the smallest tuft. `TerrainNoise` takes powers of two.
const float GRASS_GRAIN = 0.0625;
// The share of a full stand of shrubs that stands between two thickets, `LONE` of `Placement.cpp`.
const float SHRUBS_ALONE = 0.1;
// How much smaller than a thicket a bush is, `BUSH` there.
const float SHRUB_BUSH = 12.0;
// The least size of a shrub by the mean, where the largest are 1 more, and the share of its square that they cover.
const float SHRUB_LEAST = 0.4, SHRUB_COVERS = 0.89;
// How far over the ground the middle of a shrub is, by half its height.
const float SHRUB_SITS = 0.8;
// What is left of ground cover out on bare sand, `TUFTS` there.
const float GRASS_ON_SAND = 0.12;
// The darkest shade under a shrub, and that between blades of grass.
const float SHRUB_SHADE = 0.6, GRASS_SHADE = 0.1;
// How bright blades are beside an even cover of their colour: they stand in each other's shade.
const vec3 GRASS_LIT = vec3(0.4, 0.45, 0.35);

// How many of the plants of a kind are drawn as such.
float LowStands(float away, float to, float ends) {
	return clamp((1.0 - away / max(to, 1e-3)) / (1.0 - ends), 0.0, 1.0);
}

#ifndef TERRAIN_WOODS_WITHIN
vec2 LowBareAt(ivec2 cell) {
	uint at = uint(cell.y * 32 + cell.x);
	uint kept = terrainWoods.Bare[at >> 4][(at >> 2) & 3u] >> ((at & 3u) * 8u);
	return vec2(kept & 15u, (kept >> 4) & 15u) / 15.0;
}
#endif

// How much of the ground cover and of the shrubs that belong to a place near the eye has not come yet.
vec2 LowBare(vec3 place) {
#ifdef TERRAIN_WOODS_WITHIN
	return vec2(0.0);
#else
	if (terrainWoods.Low.z <= 0.0) return vec2(0.0);
	vec2 on = vec2(dot(place, terrainWoods.Across.xyz), dot(place, terrainWoods.Down.xyz)) * terrainWoods.Across.w;
	on = clamp(on + 15.5, 0.0, 30.999);
	ivec2 low = ivec2(on);
	on -= vec2(low);
	return mix(
		mix(LowBareAt(low), LowBareAt(low + ivec2(1, 0)), on.x),
		mix(LowBareAt(low + ivec2(0, 1)), LowBareAt(low + ivec2(1, 1)), on.x), on.y
	);
#endif
}

// Four noises like `TerrainNoise` for the cost of one, of squares wider than a pixel.
vec4 LowNoise(vec2 place, float metres) {
	vec2 at = place / metres, whole = floor(at), part = at - whole;
	part = part * part * (3.0 - 2.0 * part);
	int mask = int(65536.0 / metres) - 1;
	ivec2 low = ivec2(whole) & mask, high = (low + 1) & mask;
	uvec4 n = uvec4(low.x, high.x, low.x, high.x) * 1597334677u ^ uvec4(low.yy, high.yy) * 3812015801u;
	n = (n ^ (n >> 15)) * 2246822519u;
	n ^= n >> 13;
	return mix(
		mix(unpackUnorm4x8(n.x), unpackUnorm4x8(n.y), part.x), mix(unpackUnorm4x8(n.z), unpackUnorm4x8(n.w), part.x), part.y
	);
}

struct Shrub {
	// Metres back from the ground to where the way meets it, or below zero for none.
	float Back;
	vec3 Normal;
	// 0 at its foot to 1 at its top.
	float Up;
	float Luck;
};

// How much of a full stand of shrubs is at a place: they gather in thickets, and in those in bushes some four metres
// wide, as `ThicketFor` of `Placement.cpp` has them. Those that stand closer are in no bushes.
//
// @param aside From the place that `WoodAt` was asked for, metres.
float ShrubStands(vec3 aside, float width) {
	vec3 foot = woodFoot + aside;
	return mix(WoodThicket(foot, width), 1.0, SHRUBS_ALONE) * mix(1.0, WoodThicket(foot * SHRUB_BUSH, width * SHRUB_BUSH), woodBushes);
}

// The shrub that is met first on a straight way down to the ground.
//
// One stands anywhere in a square of a lattice, or none. The rows of the lattice are turned by sides of 3, 4 and 5,
// so that they run along no slope and no edge of a tile, and still go round its repeat.
//
// @param on    Metres on the tile's plane where the way ends.
// @param way   Down to there, in the axes of the tile.
// @param lean  How the ground rises along those axes.
// @param size  The metres of a shrub across and up.
// @param taken How many squares in the middle of a bush have one.
// @param lot   Which lattice.
Shrub ShrubOn(vec2 on, vec3 way, vec2 lean, vec2 size, float cell, float taken, uint lot) {
	const mat2 TURN = mat2(0.8, 0.6, -0.6, 0.8);
	Shrub found = Shrub(-1.0, vec3(0.0, 1.0, 0.0), 0.0, 0.5);
	vec2 foot = vec2(0.0);
	float chance = 1.0;
	float falls = max(dot(lean, way.xz) - way.y, 0.08);
	vec2 back = -way.xz / falls * size.y;
	int around = int(13107.2 / cell + 0.5), blocks = 1 + int(min(length(back) / cell * 1.4, 2.0));
	cell = 13107.2 / float(around);
	on = TURN * on + vec2(0.0, 65536.0) + float(lot) * 0.5 * cell;
	for (int block = 0; block < blocks; ++block) {
		ivec2 low = ivec2(floor((on + TURN * back * (float(block) + 0.5) / float(blocks)) / cell - 0.5));
		for (int index = 0; index < 4; ++index) {
			ivec2 at = low + ivec2(index & 1, index >> 1);
			// None is under zero, and a remainder of whole numbers is dear.
			ivec2 tile = at - around * ivec2((vec2(at) + 0.5) / float(around));
			uint n = uint(tile.x) * 2654435769u ^ (uint(tile.y) + lot * 40503u) * 1597334677u;
			n = (n ^ (n >> 15)) * 2246822519u;
			n ^= n >> 13;
			float number = float(n >> 22) / 1023.0;
			if (number >= taken) continue;
			vec3 luck = vec3(uvec3(n, n >> 7, n >> 14) & 127u) / 127.0;
			vec2 radius = size * 0.5 * (SHRUB_LEAST + luck.z);
			vec2 stem = ((vec2(at) + luck.xy) * cell - on) * TURN;
			// From the ground up along the way, in a space where the shrub is a ball that sits on the ground.
			vec3 start = vec3(-stem.x, 0.0, -stem.y) / radius.x, go = vec3(-way.x, 0.0, -way.z) / radius.x;
			start.y = -SHRUB_SITS;
			go.y = falls / radius.y;
			float a = dot(go, go), b = dot(start, go), root = b * b - a * (dot(start, start) - 1.0);
			if (root <= 0.0) continue;
			float far = (sqrt(root) - b) / a;
			if (far <= 0.0 || far <= found.Back) continue;
			chance = number;
			foot = stem;
			vec3 met = start + go * far;
			found = Shrub(
				far, normalize(vec3(met.x / radius.x, met.y / radius.y, met.z / radius.x)),
				(met.y + SHRUB_SITS) / (1.0 + SHRUB_SITS), float(n >> 24) / 255.0
			);
		}
	}
	// The pattern is dear, so it is asked once, for the one that is met.
	if (found.Back >= 0.0 && chance >= taken * ShrubStands(CoverBack(vec3(foot.x, 0.0, foot.y)), 0.0)) found.Back = -1.0;
	return found;
}

// @param place  From the anchor, where `WoodAt` was asked before.
// @param on     Metres on the tile's plane.
// @param way    From the eye, and the normal of the ground, in the axes of the tile.
// @param facing How far the ground faces the eye.
// @param shade  How much of the place lies under trees.
LowSeen LowSeenOn(vec3 place, vec2 on, vec3 way, vec3 normal, float shade, float free, float width) {
	LowSeen seen = LowSeen(0.0, 1.0, vec3(0.0), normal);
	free *= woodRooted * (1.0 - 0.6 * shade);
	if (free <= 0.0 || terrainWoods.Low.x <= 0.0) return seen;
	float away = length(WOOD_SIGHT(place)), facing = max(-dot(way, normal), 0.05);
	float slant = min(sqrt(max(1.0 - facing * facing, 0.0)) / facing, 12.0);
	vec2 stands = vec2(LowStands(away, terrainWoods.Low.x, GRASS_ENDS), LowStands(away, terrainWoods.Low.y, SHRUBS_END));
	if (away < max(terrainWoods.Low.x, terrainWoods.Low.y)) stands *= 1.0 - LowBare(place);
	float grasses = free * (1.0 - stands.x), shrubs = free * (1.0 - stands.y) * woodDry;
	vec4 mean = WoodPage(woodSought, WOOD_LOW + 1.0);
	// A table has no share between zero and 0.0039.
	if (grasses > 0.0 && max(mean.a * woodDry, woodEdge) > 0.002) {
		vec4 grass = WoodPage(woodSought, WOOD_LOW + 3.0);
		float full = mean.a * woodDry, reeds = 0.0;
		if (woodEdge > 0.0) {
			vec4 edge = WoodPage(woodSought, WOOD_LOW + 6.0);
			reeds = edge.a * woodEdge / max(full + edge.a * woodEdge, 1e-4);
			full += edge.a * woodEdge;
			grass.rgb = mix(grass.rgb, edge.rgb, reeds);
		}
		float left = woodStrand * mix(1.0, GRASS_ON_SAND, woodSand);
		float above = 1.0 - pow(1.0 - min(full, 0.99), left);
		// Where next to nothing grows, what does is large, stands in patches, and is seen by its height.
		float few = 1.0 - smoothstep(0.015, 0.06, above);
		// Tufts of a pixel or two, and from further off each is many: then one is more like the next.
		float octave = max(log2(width * sqrt(facing) * 1.1 / GRASS_GRAIN), 2.5 * max(few, reeds)), whole = floor(octave), part = octave - whole;
		float grain = GRASS_GRAIN * exp2(whole);
		float clear = 1.0 / (1.0 + 0.3 * max(octave - 1.0, 0.0) + 0.1 * slant);
		// Sparse and dense patches, and slow ones of lighter and of darker grass.
		vec2 patches = mix(LowNoise(on + 71.0, 8.0).xy, vec2(0.5), smoothstep(2.0, 6.0, width));
		float sparse = TerrainNoise(on + 33.0, 2.0, width) + 0.6 * patches.x - 0.8;
		float slow = 0.4 * patches.y + 0.6 * TerrainNoise(on + 17.0, 32.0, width) - 0.5;
		// A closed cover has no patches.
		above = clamp(above * (1.0 + (1.1 + 3.0 * few) * sparse * (1.0 - above * above)) * (1.0 + 0.35 * few * min(slant, 8.0)), 0.0, 0.97);
		float hides = 1.0 - pow(1.0 - above, 1.0 + 0.8 * min(slant, 3.0));
		// Slices through the tufts from the top down, each further back on the way: so a tuft stands up.
		vec2 back = -way.xz / max(-way.y, 0.2) * grain * (1.0 + part) * 1.2;
		// Few tufts are as high as they have to be where next to nothing grows, and none where nothing does.
		float over = 0.5 + 0.43 * (0.5 - above) + 0.1 * exp(-17.0 * above) - 0.9 * pow(max(above - 0.75, 0.0), 2.0) - 0.026 * min(slant, 3.0) * min(2.5 * above, 1.0), open = 1.0, lit = 0.0;
		// Two octaves that lie across each other, as rough together as one alone.
		float rough = 0.66 / sqrt(part * part + (1.0 - part) * (1.0 - part));
		bool odd = (int(whole) & 1) == 1;
		for (int slice = 2; slice >= 0; --slice) {
			float up = 0.5 * float(slice);
			vec2 at = on + back * up, turned = mat2(0.8, -0.6, 0.6, 0.8) * at + 65536.0;
			vec2 fine = LowNoise(odd ? turned : at, grain).xy, wide = LowNoise(odd ? at : turned, 2.0 * grain).xy;
			vec2 tufts = 0.5 + rough * (mix(fine, wide, part) - 0.5);
			float met = open * smoothstep(-0.05, 0.05, tufts.x - over - 0.1 * up);
			if (met <= 0.0) continue;
			lit += met * exp2(6.5 * clear * (tufts.y - 0.5)) * mix(1.0, 0.45 + 0.9 * up, clear);
			open -= met;
			if (open < 0.02) break;
		}
		float light = mix(1.0, lit / max(1.0 - open, 1e-3), step(open, 0.999)) * (1.0 + 0.7 * slow);
		seen.Hides = mix(hides, 1.0 - open, clear) * grasses * smoothstep(0.0, 0.01, above);
		// In a closed sward one sees the lit tips from the side, and from above the shade between them. Tufts that stand
		// alone are lit all over.
		vec2 lone = mix(vec2(0.9, 0.08), vec2(0.3, 0.2), smoothstep(0.1, 0.6, full));
		seen.Colour = grass.rgb * grass.rgb * GRASS_LIT * (lone.x + lone.y * min(slant, 3.0)) * (1.0 - 0.35 * few) * light * mix(vec3(0.95, 1.0, 1.05), vec3(1.15, 1.0, 0.9), clamp(light - 0.5, 0.0, 1.0));
		seen.Floor = 1.0 - GRASS_SHADE * grasses;
	}
	vec4 stand = WoodPage(woodSought, WOOD_LOW);
	float cover = stand.x * shrubs;
	if (cover > 0.002) {
		vec2 size = max(vec2(stand.z * SHRUB_WIDEST, stand.y * SHRUB_TALLEST), vec2(0.3));
		vec4 darker = WoodPage(woodSought, WOOD_LOW + 2.0);
		vec3 all = mean.rgb * mean.rgb, dark = darker.rgb * darker.rgb;
		vec3 lighter = darker.w < 0.95 ? max(all - dark * darker.w, 0.0) / (1.0 - darker.w) : all;
		// In the middle of a bush.
		float full = min(cover / (mix(WOOD_THICKETS, 1.0, SHRUBS_ALONE) * mix(1.0, WOOD_THICKETS, woodBushes)), 0.9);
		full *= woodStrand * (1.0 - woodSand);
		float alone = smoothstep(1.0, 2.6, min(size.x, size.y) / width);
		// Shapes carry the pattern themselves, one by one.
		if (alone < 1.0) cover = full * ShrubStands(vec3(0.0), width);
		float sides = 1.0 - pow(1.0 - cover * stand.w, 1.0 + 0.8 * slant * size.y / size.x);
		float hides = sides * (1.0 - alone), under = 1.0 - SHRUB_SHADE * cover * (1.0 - alone);
		vec3 colour = all, facingSun = normalize(normal + vec3(0.0, 0.4, 0.0));
		if (alone > 0.0) {
			float cell = exp2(ceil(4.0 * log2(size.x * 1.25)) * 0.25);
			// So few squares are taken that no row shows. Where that is not enough, a second lattice has the rest.
			float taken = -log(1.0 - full) * cell * cell / (SHRUB_COVERS * 0.785 * size.x * size.x);
			vec2 lean = -normal.xz / max(normal.y, 0.2), lots = vec2(min(taken, 0.8), clamp(taken - 0.8, 0.0, 1.0));
			Shrub shrub = ShrubOn(on, way, lean, size, cell, lots.x, 0u);
			if (lots.y > 0.0) {
				Shrub other = ShrubOn(on, way, lean, size, cell, lots.y, 1u);
				if (other.Back > shrub.Back) shrub = other;
			}
			float leafy = 0.0;
			if (shrub.Back >= 0.0) {
				vec2 leaf = on - way.xz * shrub.Back + vec2(0.7, 0.4) * shrub.Back * way.y;
				float coarse = exp2(ceil(log2(max(0.3 * size.x, 2.0 * width))));
				float leaves = 0.6 * TerrainNoise(leaf, coarse, 0.0) + 0.4 * TerrainNoise(leaf + 37.0, 0.5 * coarse, 0.0);
				// Its leaves are thin at the rim, and dark below and between its boughs.
				float rim = clamp(1.3 * abs(dot(shrub.Normal, way)), 0.0, 1.0);
				leafy = alone * smoothstep(-0.12, 0.12, rim * (0.17 + 0.5 * stand.w + 0.25 * pow(stand.w, 8.0)) - 0.75 * leaves);
				hides += leafy;
				float kind = step(fract(shrub.Luck * 5.7), darker.w);
				colour = mix(all, mix(lighter, dark, kind) * (0.7 + 0.6 * shrub.Luck) * mix(0.3, 1.0, shrub.Up) * (0.35 + 1.1 * leaves), alone);
				facingSun = mix(facingSun, normalize(shrub.Normal * 0.5 + normal * 2.5), alone);
			}
		}
		hides = min(hides, 1.0);
		// Shrubs stand over the grass.
		seen.Floor *= under;
		seen.Colour = mix(seen.Colour * under * seen.Hides, colour, hides) / max(mix(seen.Hides, 1.0, hides), 1e-3);
		seen.Normal = normalize(mix(normal, facingSun, hides));
		seen.Hides = mix(seen.Hides, 1.0, hides);
	}
	return seen;
}

TerrainSurface LowOver(LowSeen seen, TerrainSurface surface) {
	surface.Colour = mix(surface.Colour * seen.Floor, seen.Colour, seen.Hides);
	surface.Roughness = mix(surface.Roughness, 0.9, seen.Hides);
	surface.Dullness *= 1.0 - seen.Hides;
	return surface;
}
