// Which layers cover smooth ground at a place: by slope, height, climate and paint, with
// edges that wander.
//
// Include after defining TERRAIN_RULES, a uniform binding of the fragment stage. A
// stage that keeps the rules elsewhere defines TERRAIN_ANCHOR, TERRAIN_ROUND, TERRAIN_PLACE,
// TERRAIN_BODY(index), TERRAIN_AIR(index) and TERRAIN_RULE(index) instead, which give what the
// uniform below has, and `TerrainClimateFound`. One with a sampler for it defines TERRAIN_CLIMATES,
// its binding, and finds the climate in the pictures of `PlanetPicture.hpp`. One that
// includes `crown-sky.glsl` before with CROWN_ROWS_BINDING knows what lies under trees.
// One that defines TERRAIN_FLAT knows no round bodies, and needs only TERRAIN_ANCHOR and
// TERRAIN_RULE(index).
// `at` is metres from a point the caller picks, its anchor. Whoever fills the
// uniform works out in doubles where the anchor is, so nothing here sees a large
// number or a moved origin.
#include "engine-round.glsl"

// Whether the ground is flat. A program that draws the ground of round bodies and no other defines TERRAIN_ONLY_ROUND
// and has no code for flat ground, whose copies in each noise cost all of its pixels registers.
#ifdef TERRAIN_ONLY_ROUND
#define TERRAIN_IS_FLAT false
#else
#define TERRAIN_IS_FLAT (TERRAIN_ROUND.w <= 0.0)
#endif

struct TerrainRule {
	// Least and most degrees from level, how wide the ends are, and one when the
	// layer grows by itself, two when it is also a closed wood.
	vec4 Slope;
	// Least and most metres above the world's zero or a body's zero height, how wide the ends are, and
	// metres from the eye at which it starts to show. Below zero that is how far from
	// the edge of a river it lies.
	vec4 Height;
	// The share of the ground it covers in patches, what the bumps of `TerrainPatches` are over
	// on so much of it, and metres across a patch. w: how much of the light from above
	// the crowns over a place stop where it lies, zero for a layer that asks for no trees.
	vec4 Patch;
#ifndef TERRAIN_FLAT
	// On a round body, the coldest and the warmest it likes, how wide the ends are, and the
	// softest rock.
	vec4 Warmth;
	// The driest and the wettest, how wide the ends are, and the hardest rock.
	vec4 Damp;
#endif
};

// How strongly ground reflects whose material leaves nothing out: half as strongly as a part.
const float TERRAIN_SPECULAR = 0.5;

// Those of the fragment stage, unless who includes it says others.
#ifndef TERRAIN_UNIFORM_SET
#define TERRAIN_UNIFORM_SET 3
#define TERRAIN_SAMPLER_SET 2
#endif

#ifdef TERRAIN_WOODS_WITHIN
// `TerrainWoods` of `terrain-woods-table.glsl` for a picture, which leaves out what is missing round the eye.
struct TerrainPictureWoods {
	vec4 Eye, Shift, Table, Sun, Low;
	vec4 Of[2];
	// xyz: how the depth of the picture before its division grows along each axis. w: above zero where the front of
	// a triangle is its front there too, which a mirror swaps.
	vec4 Deep;
	vec4 Cleared[16];
};
#endif

#ifdef TERRAIN_RULES
layout(set = TERRAIN_UNIFORM_SET, binding = TERRAIN_RULES) uniform TerrainRules {
	// xz: the anchor in the noise's repeat of 65536 m. y: its metres above the
	// world's zero, or a body's zero height. w: how many layers.
	vec4 Anchor;
	TerrainRule Rows[16];
	// xyz: the anchor in the metres the map of crowns is in.
	vec4 Eye;
	// On a round body the way up at the anchor, and metres from it to the middle. w is zero on
	// flat ground.
	vec4 Round;
	// xyz: the anchor from that middle, in the noise's repeat. w: how many bodies there are.
	vec4 Place;
	// Their middles from the anchor and their radii, the one of `Round` first.
	vec4 Bodies[8];
	// Of each: the mean temperature of its sea and how high that lies, then which of the pictures
	// has its climate, or -1 for none yet and -2 for a small body that is dust all over, and how many
	// texels of it a radius is long, below zero where it has the relief in place of the climate.
	vec4 Airs[8];
#ifdef TERRAIN_WOODS_WITHIN
	TerrainPictureWoods Woods;
#endif
} terrainRules;
#define TERRAIN_ROUND terrainRules.Round
#define TERRAIN_PLACE terrainRules.Place
#define TERRAIN_BODY(index) terrainRules.Bodies[index]
#define TERRAIN_AIR(index) terrainRules.Airs[index]
#define TERRAIN_ANCHOR terrainRules.Anchor
#define TERRAIN_RULE(index) terrainRules.Rows[index]
#endif

#ifdef TERRAIN_FLAT
vec3 TerrainUp(vec3 at) {
	return vec3(0.0, 1.0, 0.0);
}
float TerrainHeight(vec3 at) {
	return at.y + TERRAIN_ANCHOR.y;
}
float TerrainLevel(vec3 normal, vec3 at) {
	return normal.y;
}
#else
// Which body a place belongs to: the one whose zero height is nearest. A pixel asks for it some ten times, which is a
// third of what far ground costs, so a program whose pixel has one place calls `TerrainOnBodyOf` first.
int terrainOnBody = -1;
int TerrainBodyAt(vec3 at) {
	if (terrainOnBody >= 0) return terrainOnBody;
	int nearest = 0, count = int(TERRAIN_PLACE.w);
	if (TERRAIN_IS_FLAT || count < 2) return 0;
	float least = 1e30;
	for (int index = 0; index < count; ++index) {
		vec4 body = TERRAIN_BODY(index);
		float over = abs(distance(at, body.xyz) - body.w);
		if (over < least) {
			least = over;
			nearest = index;
		}
	}
	return nearest;
}

void TerrainOnBodyOf(vec3 at) {
	terrainOnBody = TerrainBodyAt(at);
}

// The way up at a place, and how high it lies. Only by the first body is the eye near enough
// for metres to count.
vec3 TerrainUp(vec3 at) {
	if (TERRAIN_IS_FLAT) return vec3(0.0, 1.0, 0.0);
	int body = TerrainBodyAt(at);
	return body == 0 ? UpBeside(TERRAIN_ROUND.xyz, TERRAIN_ROUND.w, at) : normalize(at - TERRAIN_BODY(body).xyz);
}
float TerrainHeight(vec3 at) {
	if (TERRAIN_IS_FLAT) return at.y + TERRAIN_ANCHOR.y;
	int body = TerrainBodyAt(at);
	return body == 0 ? TERRAIN_ANCHOR.y + AltitudeBeside(TERRAIN_ROUND.xyz, TERRAIN_ROUND.w, 0.0, at)
		: distance(at, TERRAIN_BODY(body).xyz) - TERRAIN_BODY(body).w;
}
// The sine of how level ground lies.
float TerrainLevel(vec3 normal, vec3 at) {
	return TERRAIN_IS_FLAT ? normal.y : dot(normal, TerrainUp(at));
}
#endif

float TerrainHash(ivec2 at) {
	uint n = uint(at.x) * 1597334677u ^ uint(at.y) * 3812015801u;
	n = (n ^ (n >> 15)) * 2246822519u;
	return float((n ^ (n >> 13)) & 0xFFFFu) / 65535.0;
}

// Smooth noise in [0, 1] that repeats every 65536 metres. `metres` is a power of
// two. `width` is how many metres a pixel covers: bumps it cannot show are gone.
float TerrainNoise(vec2 place, float metres, float width) {
	float shown = 1.0 - smoothstep(0.25, 0.75, width / metres);
	if (shown <= 0.0) return 0.5;
	vec2 at = place / metres, whole = floor(at), part = at - whole;
	part = part * part * (3.0 - 2.0 * part);
	ivec2 mask = ivec2(int(65536.0 / metres) - 1), low = ivec2(whole);
	float bumps = mix(
		mix(TerrainHash(low & mask), TerrainHash((low + ivec2(1, 0)) & mask), part.x),
		mix(TerrainHash((low + ivec2(0, 1)) & mask), TerrainHash((low + ivec2(1, 1)) & mask), part.x),
		part.y
	);
	return mix(0.5, bumps, shown);
}

// The same round a body. No plane lies along all of its ground, so there it is noise in space,
// which has no stretched and no joined places. `place` is what `TerrainPlaceOf` gives.
#ifdef TERRAIN_FLAT
float TerrainNoise(vec3 place, float metres, float width) {
	return TerrainNoise(place.xz, metres, width);
}
vec3 TerrainPlaceOf(vec3 at) {
	return vec3(at.x + TERRAIN_ANCHOR.x, at.y, at.z + TERRAIN_ANCHOR.z);
}
#else
float TerrainNoise(vec3 place, float metres, float width) {
	if (TERRAIN_IS_FLAT) return TerrainNoise(place.xz, metres, width);
	float shown = 1.0 - smoothstep(0.25, 0.75, width / metres);
	if (shown <= 0.0) return 0.5;
	vec3 at = place / metres, whole = floor(at), part = at - whole;
	part = part * part * (3.0 - 2.0 * part);
	int mask = int(65536.0 / metres) - 1;
	ivec3 low = ivec3(whole);
	float levels[2];
	for (int over = 0; over < 2; ++over) {
		// A plane of the noise that is moved by its height, by odd numbers without a pattern.
		int level = (low.z + over) & mask;
		ivec2 off = ivec2(level * 7919, level * 104729);
		ivec2 square = (low.xy & mask) + off, next = ((low.xy + 1) & mask) + off;
		levels[over] = mix(
			mix(TerrainHash(square), TerrainHash(ivec2(next.x, square.y)), part.x),
			mix(TerrainHash(ivec2(square.x, next.y)), TerrainHash(next), part.x), part.y
		);
	}
	// The mean of eight corners is nearer to the middle than that of four.
	float bumps = clamp(0.5 + 1.15 * (mix(levels[0], levels[1], part.z) - 0.5), 0.0, 1.0);
	return mix(0.5, bumps, shown);
}

// Where a place lies in the noise.
vec3 TerrainPlaceOf(vec3 at) {
	return at + (TERRAIN_IS_FLAT ? vec3(TERRAIN_ANCHOR.x, 0.0, TERRAIN_ANCHOR.z) : TERRAIN_PLACE.xyz);
}
#endif

// One end of a range: nothing at zero, all at one. It wanders between the two and
// not past them, so ground inside a range is wholly covered.
float TerrainEnd(float along, float wander) {
	along = clamp(along, 0.0, 1.0);
	along += wander * 2.0 * along * (1.0 - along);
	return smoothstep(0.0, 1.0, along);
}

// One inside a range, fading out over `blend` outside it.
float TerrainRange(float value, float least, float most, float blend, float wander) {
	float width = max(blend, 1e-3);
	return TerrainEnd((value - least) / width + 1.0, wander) * TerrainEnd((most - value) / width + 1.0, wander);
}

// Whether one of a layer's patches lies here. Each layer has its own, so two of them do not
// keep to the same places. Where a pixel is too wide to show one, its share of the ground.
float TerrainPatches(vec3 place, vec4 rule, int index, float width) {
	if (rule.x >= 1.0) return 1.0;
	place += vec3(617.0, 389.0, 1129.0) * float(index);
	float shown = 1.0 - smoothstep(0.25, 0.75, width / rule.z);
	if (shown <= 0.0 || rule.x <= 0.0) return rule.x;
	float bumps = TerrainNoise(place, rule.z, 0.0) * 0.6 + TerrainNoise(place, rule.z * 0.25, width) * 0.28 +
		TerrainNoise(place, rule.z * 0.0625, width) * 0.12;
	// Its edge is broken into tufts and stones where a pixel shows those, and only soft where not.
	float torn = (TerrainNoise(place, 1.0, width) - 0.5) * 0.16 + (TerrainNoise(place, 0.25, width) - 0.5) * 0.1;
	float soft = mix(0.05, 0.13, smoothstep(0.1, 0.6, width));
	return mix(rule.x, smoothstep(-soft, soft, bumps - rule.y + torn), shown);
}

// Whether the crowns over a place are as thick as a layer wants them. None is known of outside
// their map, and by whoever has none.
const float UNDER_WOOD = 24.0; // metres over which crowns are counted
float TerrainUnderTrees(vec3 at, vec3 place, float least, float width) {
	if (least <= 0.0) return 1.0;
#ifdef CROWN_ROWS_BINDING
	vec4 window = CROWN_FRAME.Window;
	if (window.z <= 0.0) return 0.0;
	vec3 seen = CrownPlace(CROWN_FRAME, at + terrainRules.Eye.xyz);
	vec2 inside = (seen.xz - window.xy) * window.z, edge = min(inside, 1.0 - inside);
	vec4 crowns = CrownsOver(inside, 0.0);
	// A bush that stands on the ground is no roof over it.
	if (min(edge.x, edge.y) <= 0.0 || crowns.w < 1e-4) return 0.0;
	float hangs = crowns.y / crowns.w - (seen.y - window.w);
	float stops = crowns.x * (0.6 + 0.8 * TerrainNoise(place, 2.0, width)) * smoothstep(1.0, 2.5, hangs);
	// Under a tree that stands alone the grass goes on: there is mould where crowns stand together.
	float wood = smoothstep(0.14, 0.34, CrownsOver(inside, UNDER_WOOD * window.z).x);
	return smoothstep(0.6, 1.3, stops / least) * wood * smoothstep(0.0, 0.05, min(edge.x, edge.y));
#else
	return 0.0;
#endif
}

#ifndef TERRAIN_FLAT
// The degrees, the moisture and the rock of a place on a round body, as `PlanetGround::ClimateAt`
// has them. What the borders waver by, the moisture and the rock are found by the caller's means;
// the rest is latitude and height.
const float TERRAIN_WAVER = 8.0; // `PLANET_PICTURE_WAVER`
#ifdef TERRAIN_CLIMATES
layout(set = TERRAIN_SAMPLER_SET, binding = TERRAIN_CLIMATES) uniform samplerCubeArray terrainClimates;
// The level of a picture for ground that goes `width` radii from pixel to pixel. A body whose own picture is the
// smaller one, `texels` for a radius, has that in a smaller level.
float TerrainClimateLevel(float width, float texels) {
	return log2(max(width, 1.0 / texels) * 0.5 * float(textureSize(terrainClimates, 0).x));
}
// Moisture, rock and the waver from 0 to 1.
vec3 TerrainClimateFound(vec3 way, vec4 air, float radius, float width) {
	if (air.z < 0.0) return vec3(air.z < -1.5 ? 0.0 : 0.5, 0.5, 128.0 / 255.0);
	vec3 found = textureLod(terrainClimates, vec4(way, air.z), TerrainClimateLevel(width / radius, abs(air.w))).rgb;
	return air.w < 0.0 ? vec3(0.0, found.y, 128.0 / 255.0) : found;
}
// What wide patches do to the colour of the ground. `lean` is that for land, warm here and cold there. The dust of
// a body without air is one grey: old lava is dark, and what a young crater threw out is pale.
vec3 TerrainDust(vec3 at, float width, vec3 lean) {
	if (TERRAIN_IS_FLAT) return lean;
	int body = TerrainBodyAt(at);
	vec4 air = TERRAIN_AIR(body);
	if (air.z < -1.5) return vec3(1.0);
	if (air.w >= 0.0 || air.z < 0.0) return lean;
	return vec3(exp2(2.4 * TerrainClimateFound(TerrainUp(at), air, TERRAIN_BODY(body).w, width).y - 1.2));
}
// The normal of ground whose picture has its relief. The mesh is as fine near the eye, and in between
// one goes over into the other. `placeX` and `placeY` are how far the ground goes to the next pixels.
const float TERRAIN_STEEPEST = 0.75; // `PLANET_PICTURE_STEEPEST`
vec3 TerrainRelief(vec3 at, vec3 normal, vec3 placeX, vec3 placeY) {
	if (TERRAIN_IS_FLAT) return normal;
	int body = TerrainBodyAt(at);
	vec4 air = TERRAIN_AIR(body);
	if (air.w >= 0.0 || air.z < 0.0) return normal;
	float width = sqrt(length(placeX) * length(placeY)) / TERRAIN_BODY(body).w;
	float share = smoothstep(0.05, 0.25, width * -air.w);
	if (share <= 0.0) return normal;
	// As `PlanetEastOf` has them.
	vec3 way = TerrainUp(at), east = vec3(way.z, 0.0, -way.x);
	east = dot(east, east) < 1e-12 ? vec3(1.0, 0.0, 0.0) : normalize(east);
	vec2 slope = (textureLod(terrainClimates, vec4(way, air.z), TerrainClimateLevel(width, -air.w)).rb * 255.0 - 128.0) / 127.0 *
		TERRAIN_STEEPEST;
	return normalize(mix(normal, normalize(way - east * slope.x - cross(way, east) * slope.y), share));
}
#else
vec3 TerrainClimateFound(vec3 way, vec4 air, float radius, float width);
#endif
vec3 TerrainClimateAt(vec3 at, float height, float width) {
	int body = TerrainBodyAt(at);
	vec3 way = TerrainUp(at);
	vec4 air = TERRAIN_AIR(body);
	vec3 found = TerrainClimateFound(way, air, TERRAIN_BODY(body).w, width);
	float even = air.x - (way.y * way.y - 1.0 / 3.0) * 45.0 - max(height - air.y, 0.0) * 0.0065;
	return vec3(even + (found.z * 255.0 - 128.0) / 127.0 * TERRAIN_WAVER, found.xy);
}
#endif

// Of the roads and pads of a place, the two that cover most of it: their layers and how much
// of the ground each hides, the larger first. `terrain-works.glsl` finds them.
struct TerrainWorkCover {
	uvec2 Ids;
	vec2 Shares;
};
const TerrainWorkCover TERRAIN_NO_WORKS = TerrainWorkCover(uvec2(0u), vec2(0.0));

#if defined(TERRAIN_WOODS) || defined(TERRAIN_WOODS_WITHIN)
// How far a place is a glade in a forest, which has the ground of the grassland beside it.
float terrainGlade = 0.0;
const float TERRAIN_GLADE_DAMP = 0.34; // the moisture of such land
#endif

// The four layers that cover a place most.
//
// `painted` has one for the layer somebody painted there, all zero for none.
// `ids` and `weights` go from the largest down, with the fifth one's weight taken
// from each so that a layer comes in from nothing. One weight is always above
// zero. `shore` is metres from the edge of the nearest river, below zero in it, and
// large where none is known. A layer that starts at a distance is never among them: `farId` is the
// largest of those and `farShare` how much it covers once it shows, zero for none.
// `works` lie over all of them.
void TerrainWeightsWide(
	vec3 at, vec3 normal, vec4 painted[4], TerrainWorkCover works, float shore, float width, out uvec4 ids, out vec4 weights, out uint farId, out float farShare
) {
	vec3 place = TerrainPlaceOf(at);
#ifdef TERRAIN_FLAT
	const bool onBody = false;
#else
	bool onBody = TERRAIN_ROUND.w > 0.0;
#endif
	float height = TerrainHeight(at), slope = degrees(acos(clamp(TerrainLevel(normal, at), -1.0, 1.0)));
	// Edges wander, so no contour line shows.
	// Round a body the ground may be level for kilometres and all of it at the end of a range, so
	// there it takes them longer to.
	float shortest = onBody ? 64.0 : 16.0;
	float wander = TerrainNoise(place, shortest, width) + TerrainNoise(place, shortest * 4.0, width) * 1.5 - 1.25;
	// Climates go over into each other in kilometres, and there short waves would be a pattern of
	// spots all the way.
	vec3 climate = vec3(0.0);
	float drift = 0.0;
#ifndef TERRAIN_FLAT
	if (onBody) {
		climate = TerrainClimateAt(at, height, width);
#if defined(TERRAIN_WOODS) || defined(TERRAIN_WOODS_WITHIN)
		climate.y = mix(climate.y, min(climate.y, TERRAIN_GLADE_DAMP), terrainGlade);
#endif
		drift = TerrainNoise(place, 128.0, width) + TerrainNoise(place, 512.0, width) * 1.5 - 1.25;
	}
#endif
	int count = int(TERRAIN_ANCHOR.w);
	float grown = 1.0, fifth = 0.0, bare = (1.0 - works.Shares.x) * (1.0 - works.Shares.y);
	for (int index = 0; index < count; ++index)
		if (TERRAIN_RULE(index).Height.w <= 0.0) grown -= painted[index >> 2][index & 3];
	grown = max(grown, 0.0);
	farId = 0u;
	farShare = 0.0;
	ids = uvec4(0u);
	weights = vec4(0.0);
	// From the top layer down, with what those above leave open: under one that covers all no other is
	// looked for, and no array holds the shares, which costs a third of the whole pass.
	float open = 1.0;
	for (int index = count - 1; index >= 0; --index) {
		TerrainRule rule = TERRAIN_RULE(index);
		float paint = painted[index >> 2][index & 3];
		// The first layer is under all the others, so bare ground is that.
		bool far = rule.Height.w > 0.0, first = index == 0 && !far;
		float cover = first ? 1.0 : 0.0;
		if (!first && (open > 0.0 || far))
			cover = min(rule.Slope.w, 1.0) *
				TerrainRange(slope, rule.Slope.x, rule.Slope.y, rule.Slope.z, wander) *
				TerrainRange(height, rule.Height.x, rule.Height.y, rule.Height.z, wander);
#ifndef TERRAIN_FLAT
		if (onBody && !first)
			cover *= TerrainRange(climate.x, rule.Warmth.x, rule.Warmth.y, rule.Warmth.z, drift) *
				TerrainRange(climate.y, rule.Damp.x, rule.Damp.y, rule.Damp.z, drift) *
				TerrainRange(climate.z, rule.Warmth.w, rule.Damp.w, 0.2, drift);
#endif
		if (!first && cover > 0.0 && rule.Height.w < 0.0) {
			// Less than half as wide in one place and twice in another, as gravel lies. No
			// wider than the 6 metres from a river for which `shore` is known.
			float reach = 1.0 - rule.Height.w, bank = wander;
			if (shore > 0.0 && shore < 6.0) bank += (TerrainNoise(place, 4.0, width) + TerrainNoise(place, 1.0, width) - 1.0) * 1.6;
			cover *= TerrainEnd(reach - max(shore, 0.0) * max(exp2(bank), reach / 6.0), bank);
		}
		if (!first && cover > 0.0) {
			float patches = TerrainPatches(place, rule.Patch, index, width);
			// The bed under the water is gravel all over, whatever there is of it on the banks.
			if (rule.Height.w < 0.0) patches = mix(1.0, patches, smoothstep(-0.2, 0.2, shore));
			cover *= patches * TerrainUnderTrees(at, place, rule.Patch.w, width);
		}
		if (far) {
			// In patches, as woods are, but for a layer that draws its own trees.
			if (cover > 0.0 && rule.Slope.w < 1.5)
				cover *= smoothstep(
					0.35, 0.6, TerrainNoise(place, 128.0, width) * 0.6 + TerrainNoise(place, 32.0, width) * 0.4
				);
			cover = max(cover, paint);
			if (cover > 0.0 && cover >= farShare) {
				farShare = cover;
				farId = uint(index);
			}
			continue;
		}
		float share = cover * open * grown + paint;
		open *= 1.0 - cover;
		uint id = uint(index);
		share = share * bare + (id == works.Ids.x ? works.Shares.x : 0.0) +
			(id == works.Ids.y ? works.Shares.y * (1.0 - works.Shares.x) : 0.0);
		if (share <= 0.0) continue;
		// Each of the four hands down what the new one pushes out.
		for (int rank = 0; rank < 4; ++rank)
			if (share >= weights[rank]) {
				float lower = weights[rank];
				uint other = ids[rank];
				weights[rank] = share;
				ids[rank] = id;
				share = lower;
				id = other;
			}
		fifth = max(fifth, share);
	}
	farShare *= bare;
	weights = max(weights - fifth, 0.0);
	// Five that are equal would leave nothing.
	weights.x += 1e-4;
}

// The same for whoever has no pixel, such as a bake with its own width of texel.
void TerrainWeights(
	vec3 at, vec3 normal, vec4 painted[4], out uvec4 ids, out vec4 weights, out uint farId, out float farShare
) {
	TerrainWeightsWide(at, normal, painted, TERRAIN_NO_WORKS, 1e9, 0.0, ids, weights, farId, farShare);
}
