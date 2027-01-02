// What a pass over the water of a round body is told beside `WaterView` and `WaterBodyRow`:
// `render::RoundWaterRows`, which goes where the waves of flat water go.
//
// Include after water-common.glsl.
#ifndef WATER_ROUND_ROWS_GLSL
#define WATER_ROUND_ROWS_GLSL

#include "engine-water-round.glsl"

// Where a river comes into the water, `render::SeaMouthRow`, see `engine/water/RoundMouths.hpp`.
const int MOUTH_POINTS = 8, MOUTH_CROSSING = 2, MOUTH_COAST = 4, MOST_MOUTHS = 11;
struct WaterMouth {
	// xy where it is in the pattern of ripples and foam, z metres from there past which there is
	// nothing of it, w the earth of the river.
	vec4 Place;
	// xy the way its X goes along there, z metres at which the waves are whole, w metres a second.
	vec4 Axis;
	// x metres of its plume, y how much there is of all this, z what its rags are drawn by, w how white
	// the river comes down. For one that runs out of a lake w is below zero, the metres in which it
	// takes over, and z how much it falls a metre.
	vec4 More;
	// `MouthCourse::Points`: xy the place, z metres aside, w how much is the river's.
	vec4 Points[MOUTH_POINTS];
};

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
	// goes, z how much the picture is of a lake: 1 with `shoreNow` as its mask, w how wide a cell of the
	// ground may be for each metre it is from the eye.
	vec4 Reach;
	// Of a lake: xyz the two ways its mask lies along, in the frame of the anchor, and w one over how
	// far it goes along them on a ball of radius one.
	//@{
	vec4 LakeX;
	vec4 LakeZ;
	//@}
	// Of rivers, which are told by metres from the middle of a window of their own: xyz where that is, in
	// the frame of the anchor. `LakeX` and `LakeZ` are the ways its X and Z go along, and their w where
	// that middle lies in the pattern of ripples and foam.
	vec4 Window;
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
	// The map of what clouds take of the sun, as `PlanetCloudShade` wants it, its two axes, and the
	// middle of the ball, all in the frame of the anchor. No clouds without a w of the controls.
	//@{
	vec4 CloudRegions[4];
	vec4 CloudControls;
	vec4 CloudRight;
	vec4 CloudOver;
	vec4 CloudMiddle;
	//@}
	// What the water of rivers looks like without earth: `Colour`, `Absorption` and `Look` of
	// `WaterBodyRow`. The last w is how many mouths there are, and the one before how much of the
	// wind over this water there is over rivers. Further mouths are not there.
	//@{
	vec4 MouthColour;
	vec4 MouthAbsorption;
	vec4 MouthLook;
	//@}
	WaterMouth Mouths[MOST_MOUTHS];
};

// Where water at rest lies, in the frame of the anchor.
vec3 WaterRoundAt(RoundPlace place, float level) {
	return place.Ground + place.Up * level;
}

// The same for a place of a window of rivers, and `turn` from level ground there, whose X and Z are those
// of the window, to the frame of the anchor.
RoundPlace WaterWindowAt(vec2 from, float radius, vec3 axisX, vec3 axisZ, vec3 middle, out mat3 turn) {
	mat3 window = mat3(axisX, cross(axisZ, axisX), axisZ);
	RoundPlace place = RoundPlaceAt(from, radius);
	turn = window * mat3(FromLevel(vec3(1.0, 0.0, 0.0), place.Up), place.Up, FromLevel(vec3(0.0, 0.0, 1.0), place.Up));
	place.Ground = window * place.Ground + middle;
	place.Up = turn[1];
	place.Sinks = place.Up.y - 1.0;
	return place;
}

// Metres of ground that a river still lies over at its banks, with cells so wide. The line where flat
// triangles come out of the water has their corners, and the water ends softly there.
float WaterBankStands(float cell) {
	return clamp(0.07 * cell, 0.02, 0.5);
}

// The same where the surface has a normal with this Y. Where a steep river bends, the triangles of its bed go
// straight on and lie over its water.
float WaterBedStands(float cell, float up) {
	float steep = sqrt(max(1.0 - up * up, 0.0)) / max(up, 0.3);
	return WaterBankStands(cell) + min(0.6 * cell * smoothstep(0.1, 0.5, steep) * steep, 6.0);
}

// The wave of flat water that goes as one of the ball does round a place.
//
// @param rest The place in the pattern.
WaterWaveRow WaterRoundRow(WaterWaveRow row, float radius, RoundPlace place, vec2 rest) {
	RoundWave wave = RoundWaveAtPlace(vec3(row.Shape.x, row.Motion.w, row.Shape.y), row.Shape.z, radius, place);
	return WaterWaveRow(
		vec4(wave.Way, row.Shape.z, row.Shape.w * RoundWaveShare(row.Shape.z, radius, wave.Cosine)),
		vec4(row.Motion.xy, row.Motion.z + wave.Further - row.Shape.z * dot(wave.Way, rest), 0.0));
}

#endif
