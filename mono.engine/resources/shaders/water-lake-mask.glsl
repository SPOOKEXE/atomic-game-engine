// Where a lake of a planet's map lies: how much of what is round a place is that lake, as
// `PlanetGround::LakeAt` says it.
//
// Before this, declare the block `rows` with `WaterRoundRows` in it and the image `shoreNow`, which
// is the lake's mask here: such water has no map of a shore.
#ifndef WATER_LAKE_MASK_GLSL
#define WATER_LAKE_MASK_GLSL

// The least share that has water, and those from which waves begin and at which they are whole, as in
// RoundWater.cpp.
const float LAKE_LEAST = 0.02, LAKE_CALM = 0.45, LAKE_WHOLE = 0.75;

// One for a sea.
float WaterLakeShare(vec2 rest) {
	if (rows.Rows.Reach.z < 0.5) return 1.0;
	vec2 at = (rest - rows.Rows.Lake.xy) / rows.Rows.Lake.z;
	if (max(abs(at.x), abs(at.y)) >= 1.0) return 0.0;
	return textureLod(shoreNow, vec3(at * 0.5 + 0.5, 0.0), 0.0).r;
}

float WaterLakeCalm(float share) {
	return smoothstep(LAKE_CALM, LAKE_WHOLE, share);
}

#endif
