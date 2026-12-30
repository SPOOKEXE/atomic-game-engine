// The table of `scene::FarWoods`: how the woods of each climate stand.
//
// Include after `terrain-weights.glsl`, with TERRAIN_WOODS a uniform binding of the stage and
// TERRAIN_WOODS_TABLE one of its samplers.
layout(set = TERRAIN_SAMPLER_SET, binding = TERRAIN_WOODS_TABLE) uniform sampler3D terrainWoodPages;
layout(set = TERRAIN_UNIFORM_SET, binding = TERRAIN_WOODS) uniform TerrainWoods {
	// x: how many pixels a metre is one metre from the eye. y: metres from there at which the last
	// tree stands, zero for no woods. z: metres at which the crowns end. w: metres the shell lies
	// over the ground.
	vec4 Eye;
	// Where the pattern of the copses begins, and in w whether there is a sea.
	vec4 Shift;
	// The coldest of the table and one over how many degrees it has, one over its metres over the sea,
	// and one over how much of the woods is grown.
	vec4 Table;
	// xyz: towards the sun.
	vec4 Sun;
	// xy: metres from the eye at which the last ground cover and the last shrub stand. z: 1 where some of
	// them have not come yet.
	vec4 Low;
	// The axes of the cells around the eye that say where, and in w one over the metres of one.
	vec4 Across;
	vec4 Down;
	// 32 rows of 32 cells, a byte each: how much of the ground cover is missing in the low half of it, and
	// of the shrubs in the high.
	uvec4 Bare[64];
} terrainWoods;

const float WOOD_TALLEST = 80.0, WOOD_WIDEST = 32.0; // `scene::FarWoods`
const float SHRUB_TALLEST = 5.0, SHRUB_WIDEST = 8.0, GRASS_TALLEST = 2.0;
const vec3 WOOD_TEXELS = vec3(64.0, 32.0, 8.0);
// The top of a giant, by the height of its wood.
const float WOOD_GIANT = 1.25;

vec4 WoodPage(vec3 at, float page) {
	return textureLod(terrainWoodPages, vec3(at.xy, (at.z + page) / 9.0), 0.0);
}

// What nearly every tree wants of slope: 1 on land up to 25 degrees steep, 0 from 40 on.
//
// @param level As `TerrainLevel` gives it.
float WoodRoots(float level) {
	return smoothstep(0.0, 1.0, (40.0 - degrees(acos(clamp(level, -1.0, 1.0)))) / 15.0);
}

// Where in the table a place is.
//
// @param over Metres over the sea.
vec3 WoodSeek(vec3 climate, float over) {
	vec3 seek = vec3(
		(climate.x - terrainWoods.Table.x) * terrainWoods.Table.y, climate.y,
		terrainWoods.Shift.w > 0.5 ? over * terrainWoods.Table.z : 1.0
	);
	return (clamp(seek, 0.0, 1.0) * (WOOD_TEXELS - 1.0) + 0.5) / WOOD_TEXELS;
}
