// What a pass over the water of a round body is told beside `WaterView` and `WaterBodyRow`:
// `render::RoundWaterRows`, which goes where the waves of flat water go.
//
// Include after water-common.glsl.
#ifndef WATER_ROUND_ROWS_GLSL
#define WATER_ROUND_ROWS_GLSL

#include "engine-water-round.glsl"

struct WaterRoundRows {
	// As they are at the anchor. `Shape.xy` is the axis over X and Z of its frame and `Motion.w` the
	// axis up there, together `AxisX`, `AxisZ` and `Sine` of `RoundWave`.
	WaterWaveRow Row[WATER_MAXIMUM_WAVES];
	// x metres from the middle of the ball to its zero height, y metres of the water over that,
	// zw where the anchor lies in the pattern of ripples and foam.
	vec4 Ball;
	// xyz the way up at the eye, w metres the eye is over the water.
	vec4 Eye;
	// x metres from the eye to which the mesh is what one sees, y metres along the ground to which it
	// goes, z how much the picture is of a lake: 1 with `shoreNow` as its mask.
	vec4 Reach;
	// Of a lake: xyz the two ways its mask lies along, in the frame of the anchor, and w one over how
	// far it goes along them on a ball of radius one.
	//@{
	vec4 LakeX;
	vec4 LakeZ;
	//@}
	// The wind over the sea: its axis like that of a wave, w metres a second.
	vec4 Wind;
	// The light before the air: of the sun, of what is the same everywhere, and of the sky.
	//@{
	vec4 Direct;
	vec4 Ambient;
	vec4 Outdoor;
	//@}
	// `PlaceRows`, turned into the frame of the anchor.
	vec4 PlaceHead[12];
	vec4 PlaceTable[48];
};

// Where water at rest lies, in the frame of the anchor.
vec3 WaterRoundAt(RoundPlace place, float level) {
	return place.Ground + place.Up * level;
}

// The waves of flat water that go as those of the ball do round one place.
//
// @param rest The place in the pattern, and `from` how far that is from the anchor.
#define WATER_ROUND_WAVES(rows, waves_, place, rest, count) \
	for (int index_ = 0; index_ < (count); index_++) { \
		WaterWaveRow row_ = rows.Row[index_]; \
		RoundWave wave_ = \
			RoundWaveAtPlace(vec3(row_.Shape.x, row_.Motion.w, row_.Shape.y), row_.Shape.z, rows.Ball.x, place); \
		waves_.Row[index_].Shape = vec4(wave_.Way, row_.Shape.z, \
			row_.Shape.w * RoundWaveShare(row_.Shape.z, rows.Ball.x, wave_.Cosine)); \
		waves_.Row[index_].Motion = vec4(row_.Motion.xy, \
			row_.Motion.z + wave_.Further - row_.Shape.z * dot(wave_.Way, rest), 0.0); \
	}

#endif
