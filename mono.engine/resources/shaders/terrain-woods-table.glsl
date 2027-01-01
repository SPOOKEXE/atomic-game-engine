// The table of `scene::FarWoods`: how the woods of each climate stand.
//
// Include after `terrain-weights.glsl`, with TERRAIN_WOODS a uniform binding of the stage and
// TERRAIN_WOODS_TABLE one of its samplers. A program with too many blocks defines TERRAIN_WOODS_WITHIN: the block
// of the rules, `terrain-weights.glsl`, then has these too.
layout(set = TERRAIN_SAMPLER_SET, binding = TERRAIN_WOODS_TABLE) uniform sampler3D terrainWoodPages;
#ifdef TERRAIN_WOODS_WITHIN
#define terrainWoods terrainRules.Woods
#else
layout(set = TERRAIN_UNIFORM_SET, binding = TERRAIN_WOODS) uniform TerrainWoods {
	// x: how many pixels a metre is one metre from the eye. y: metres from there at which the last
	// tree stands, zero for no woods. z: metres at which the crowns end. w: metres the shell lies
	// over the ground.
	vec4 Eye;
	// Where the pattern of the copses begins, and in w one over how many pages the table has.
	vec4 Shift;
	// The coldest of the table and one over how many degrees it has, one over its metres over the sea,
	// and one over how much of the woods is grown.
	vec4 Table;
	// xyz: towards the sun. w: `CrownShade` of the plants.
	vec4 Sun;
	// xy: metres from the eye at which the last ground cover and the last shrub stand. z: 1 where some of
	// them have not come yet. w: how many places were cleared.
	vec4 Low;
	// The axes of the cells around the eye that say where, and in w one over the metres of one.
	vec4 Across;
	vec4 Down;
	// Of each body: which of the tables is its own, times two, and one more where it has a sea. Below zero
	// for a body without any.
	vec4 Of[2];
	// 32 rows of 32 cells, a byte each: how much of the ground cover is missing in the low half of it, and
	// of the shrubs in the high.
	uvec4 Bare[64];
	// Where the plants were taken away, `scene::ClearedPlace`: xyz from where places are measured, w the radius.
	vec4 Cleared[16];
} terrainWoods;
#endif

const float WOOD_TALLEST = 80.0, WOOD_WIDEST = 32.0; // `scene::FarWoods`
const float SHRUB_TALLEST = 5.0, SHRUB_WIDEST = 8.0, GRASS_TALLEST = 2.0;
const vec3 WOOD_TEXELS = vec3(64.0, 32.0, 8.0);
// How many pages it has, and how many of them are the kinds of trees. After those come the low plants.
const float WOOD_KINDS = 6.0, WOOD_PAGES = 9.0 + WOOD_KINDS, WOOD_LOW = 2.0 + WOOD_KINDS;
// The top of a giant, by the height of its wood.
const float WOOD_GIANT = 1.25;

// @param at What `WoodSeek` gives.
vec4 WoodPage(vec3 at, float page) {
	return textureLod(terrainWoodPages, vec3(at.xy, (at.z + page) * terrainWoods.Shift.w), 0.0);
}

// What `Of` says of a body, and whether it has a sea.
float WoodsOf(int body) {
	return terrainWoods.Of[body >> 2][body & 3];
}
bool WoodSea(float of) {
	return fract(of * 0.5) > 0.25;
}

// How much of a full wood stands on a slope: 1 on land up to 33 degrees steep, 0 from 55 on. That is more than one tree
// wants, for many try to stand at every place.
//
// @param level As `TerrainLevel` gives it.
float WoodRoots(float level) {
	return smoothstep(0.0, 1.0, (55.0 - degrees(acos(clamp(level, -1.0, 1.0)))) / 22.0);
}
// The same for grass and shrubs, which leave rock bare.
float LowRoots(float level) {
	return smoothstep(0.0, 1.0, (40.0 - degrees(acos(clamp(level, -1.0, 1.0)))) / 15.0);
}

// Where in the table a place is.
//
// @param of   As `WoodsOf` gives it, zero or more.
// @param over Metres over the sea.
vec3 WoodSeek(float of, vec3 climate, float over) {
	vec3 seek = vec3(
		(climate.x - terrainWoods.Table.x) * terrainWoods.Table.y, climate.y,
		WoodSea(of) ? over * terrainWoods.Table.z : 1.0
	);
	seek = (clamp(seek, 0.0, 1.0) * (WOOD_TEXELS - 1.0) + 0.5) / WOOD_TEXELS;
	seek.z += floor(of * 0.5) * WOOD_PAGES;
	return seek;
}
