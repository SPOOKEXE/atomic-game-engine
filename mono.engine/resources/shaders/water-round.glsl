// Water round a ball for the shaders of flat water.
//
// Every pixel has a frame of its own in which the water at it is level and +Y is up. `WaterGoRound`
// puts the view, the light and the waves into that frame, and from there on the shader is the one
// flat water has. So `view` and `body` are plain variables here and not blocks, and `WATER_ROW` says a
// wave.
//
// Before this, include water-common.glsl and declare the image `shoreNow`, and define WATER_CLOUD_MAP as
// the image with the shadows of clouds where there is one. After it, call
// `WaterGoRound` first of all.
#ifndef WATER_ROUND_GLSL
#define WATER_ROUND_GLSL

#include "water-round-rows.glsl"
#ifdef WATER_CLOUD_MAP
#include "planet-cloud-shade.glsl"
#endif

layout(set = 3, binding = 0) uniform View {
	WaterView Row;
} viewThere;
layout(set = 3, binding = 1) uniform Body {
	WaterBodyRow Row;
} bodyThere;
layout(set = 3, binding = 2) uniform Waves {
	WaterRoundRows Rows;
} rows;

struct WaterViewHere {
	WaterView Row;
} view;
struct WaterBodyHere {
	WaterBodyRow Row;
} body;
// Where the pixel is, on the ball and in the pattern. The waves and the lamps there are worked out one by one
// where they are asked for: a device is slow with rows of them that a pixel has to keep.
RoundPlace placeHere;
vec2 restHere;

WaterWaveRow WaterRowHere(int index) {
	return WaterRoundRow(rows.Rows.Row[index], rows.Rows.Ball.x, placeHere, restHere);
}
#define WATER_ROW(index) WaterRowHere(index)
// What `WaterLostSlope` says of the waves that were summed last.
float lostHere = 0.0;
#define WATER_WAVES_LOST lostHere

#define AIR_HEAD(row) rows.Rows.PlaceHead[row]
#define AIR_TABLE(row) rows.Rows.PlaceTable[row]
#include "engine-place.glsl"
#include "engine-air.glsl"
#include "water-lake-mask.glsl"
#ifdef WATER_ROUND_RIVER
#include "river-silt.glsl"
#elif defined(WATER_ROUND_MOUTHS)
#include "water-mouth.glsl"
#endif

// From the frame of the pixel to that of the anchor.
mat4 waterThere;
vec4 WaterLampHere(int index) {
	vec4 lamp = viewThere.Row.LampPlace[index];
	return vec4(transpose(mat3(waterThere)) * (lamp.xyz - waterThere[3].xyz), lamp.w);
}
#define WATER_LAMP_PLACE(index) WaterLampHere(index)
#define WATER_LAMP_COLOUR(index) viewThere.Row.LampColour[index]

// How far the pixel shows the ball itself and not the mesh, 0 to 1.
float waterBall = 0.0;

// Lays the frame round the water that rests at `rest`, a place in the pattern, `level` metres high.
//
// @param place Where that is.
// @param turn  From the frame of the pixel to that of the anchor.
void WaterFrameAt(vec2 rest, float level, RoundPlace place, mat3 turn) {
	vec3 there = WaterRoundAt(place, level), here = vec3(rest.x, level, rest.y);
	mat3 back = transpose(turn);
	vec3 moved = there - turn * here;
	waterThere = mat4(vec4(turn[0], 0.0), vec4(turn[1], 0.0), vec4(turn[2], 0.0), vec4(moved, 1.0));
	mat4 onward = mat4(vec4(back[0], 0.0), vec4(back[1], 0.0), vec4(back[2], 0.0), vec4(here - back * there, 1.0));

	view.Row = viewThere.Row;
	view.Row.ViewProjection = viewThere.Row.ViewProjection * waterThere;
	view.Row.InverseViewProjection = onward * viewThere.Row.InverseViewProjection;
	view.Row.LightViewProjection = viewThere.Row.LightViewProjection * waterThere;
	view.Row.Eye.xyz = back * (viewThere.Row.Eye.xyz - there) + here;
	view.Row.CameraDepth =
		vec4(back * viewThere.Row.CameraDepth.xyz, viewThere.Row.CameraDepth.w + dot(viewThere.Row.CameraDepth.xyz, moved));
	view.Row.Sun.xyz = back * viewThere.Row.Sun.xyz;
	mat3 world = mat3(viewThere.Row.World[0].xyz, viewThere.Row.World[1].xyz, viewThere.Row.World[2].xyz) * turn;
	for (int axis = 0; axis < 3; axis++)
		view.Row.World[axis].xyz = world[axis];
	vec3 sunlight = rows.Rows.Direct.rgb * SunThroughAir(there);
#ifdef WATER_CLOUD_MAP
	if (rows.Rows.CloudControls.w < 0.0) {
		vec3 from = there - rows.Rows.CloudMiddle.xyz;
		sunlight *= PlanetCloudShade(WATER_CLOUD_MAP, rows.Rows.CloudRegions, rows.Rows.CloudControls,
			vec2(dot(from, rows.Rows.CloudRight.xyz), dot(from, rows.Rows.CloudOver.xyz)), level);
	}
#endif
	view.Row.SunColour = vec4(sunlight, viewThere.Row.SunColour.a);
	view.Row.Ambient =
		vec4(rows.Rows.Ambient.rgb + rows.Rows.Outdoor.rgb * SkyOverPlace(there), viewThere.Row.Ambient.a);

	body.Row = bodyThere.Row;
	// What every water round a ball is, said here, so that a device leaves out all that is for other kinds
	// and for shores that waves run up.
#ifdef WATER_ROUND_RIVER
	body.Row.Extent.w = float(WATER_RIVER);
#else
	body.Row.Extent.w = float(WATER_OCEAN);
#endif
	body.Row.Shore = WaterShoreRow(vec4(0.0), vec4(0.0), vec4(0.0));
	placeHere = place;
	restHere = rest;
	RoundWave wind = RoundWaveAtPlace(rows.Rows.Wind.xyz, 1.0, rows.Rows.Ball.x, place);
	body.Row.Wind.xy = wind.Way * rows.Rows.Wind.w;
#ifdef WATER_ROUND_RIVER
	// Its window may lie turned.
	body.Row.Wind.xy = (back * FromLevel(vec3(body.Row.Wind.x, 0.0, body.Row.Wind.y), place.Up)).xz;
#endif
}

// Where the pixel's ray meets the ball the water is, seen from outside, or false where it goes by.
// Then `at` is the horizon under it, for waves stand a little over that.
//
// @param way Of length one, from the eye.
bool WaterOnBall(vec3 way, out vec3 at) {
	vec3 up = rows.Rows.Eye.xyz;
	float shell = rows.Rows.Ball.x + rows.Rows.Ball.y, over = rows.Rows.Eye.w;
	float far = BallAlong(up, shell, over, way);
	bool meets = far > 0.0;
	if (!meets) {
		float sinks = -sqrt(over * (2.0 * shell + over)) / (shell + over);
		vec3 level = way - up * dot(way, up);
		// A little on this side of it, where water is still seen from above.
		way = normalize(normalize(level) * sqrt(1.0 - sinks * sinks) + up * sinks * 1.0005);
		far = BallAlong(up, shell, over, way);
	}
	at = viewThere.Row.Eye.xyz + way * max(far, 0.0);
	return meets;
}

#ifndef WATER_ROUND_NO_SURFACE
#ifdef WATER_ROUND_RIVER
// As `water-surface.vert` hands them over, in the window the river was laid out in.
layout(location = 0) in vec3 inWorld;
layout(location = 1) in vec2 inRest;
layout(location = 2) in vec4 inFlow;
layout(location = 3) in vec3 inWater;
layout(location = 4) in vec3 inNormal;
layout(location = 5) in vec4 inChannel;
layout(location = 6) in float inWidth;
layout(location = 7) in vec3 inCarries;
layout(location = 8) in float inLuck;
#else
layout(location = 0) in vec3 meshWorld;
layout(location = 1) in vec2 meshRest;

// What the vertices of flat water hand over.
//@{
vec3 inWorld;
vec2 inRest;
vec4 inFlow = vec4(0.0);
vec3 inWater;
vec3 inNormal = vec3(0.0, 1.0, 0.0);
vec4 inChannel = vec4(0.0);
float inWidth = 0.0;
float inLuck = 0.0;
//@}
#endif

// How sure it is that a pixel shows water and no land, 0 to 1. Far off the ground is made of flat
// triangles, whose middles hang metres under the ball, and low land there under the sea.
//
// @param ground, axial Metres along the view to what lies behind the water and to the water.
float WaterClearsGround(float ground, float axial) {
	vec3 ray = inWorld - view.Row.Eye.xyz;
	float cell = length(ray) * rows.Rows.Reach.w;
	float hangs = cell * cell / (2.0 * rows.Rows.Ball.x);
	float over = (ground - axial) / max(axial, 1e-3) * abs(ray.y);
#ifdef WATER_ROUND_RIVER
	// Over what stands out a little it thins out, as `WaterRiverShown` says.
	return over > -WaterBedStands(cell, inNormal.y) ? 1.0 : 0.0;
#endif
	return ground < axial ? 0.0 : hangs < 1e-3 ? 1.0 : smoothstep(hangs, 1.5 * hangs, over);
}

#ifdef WATER_ROUND_RIVER
// How much of a river is seen so many metres over still water, `water::RiverShown`. In between the
// two look the same.
float RiverOverStill(float over) {
	return smoothstep(0.02, 0.12, over);
}

// How much of a river there is by its banks and over other water, 0 to 1.
//
// @param depth Metres of it over the ground, below zero where that stands out.
// @param film  Metres that show in full.
float WaterRiverShown(float depth, float film) {
	float cell = distance(inWorld, view.Row.Eye.xyz) * rows.Rows.Reach.w, stands = WaterBankStands(cell);
	float half_ = 0.5 * abs(inWidth), inside = half_ - abs(inChannel.y);
	return smoothstep(-WaterBedStands(cell, inNormal.y), max(film, stands), depth) * smoothstep(0.0, clamp(0.12 * half_, 0.1, 3.0), inside) *
		RiverOverStill(inCarries.y);
}
#endif

// How much there is of the net of light on the bed. Far from the eye it is as fine as a pixel.
float WaterNetNear() {
	return 1.0 - smoothstep(20.0, 60.0, distance(view.Row.Eye.xyz, inWorld));
}

#ifdef WATER_ROUND_MOUTHS
// How much the water still is that of a river which has just come into it.
float mouthNear = 0.0;
#endif
#ifdef WATER_MOUTHS_LEAVE
// What `WaterMouths` says of a lake.
float lakeGone = 0.0;
bool lakeUnder = false;
#endif

// @return The depth to write.
#ifdef WATER_ROUND_RIVER
float WaterGoRound() {
	mat3 turn;
	RoundPlace place = WaterWindowAt(
		inRest, rows.Rows.Ball.x, rows.Rows.LakeX.xyz, rows.Rows.LakeZ.xyz, rows.Rows.Window.xyz, turn);
	WaterFrameAt(inRest, inWorld.y, place, turn);
	float silt = inCarries.x;
	body.Row.Colour = vec4(SiltColour(body.Row.Colour.rgb, silt), SiltDensity(body.Row.Colour.a, silt));
	body.Row.Absorption.rgb += SILT_TAKES * silt;
	body.Row.Drying.w *= (1.0 - smoothstep(0.08, 0.35, silt)) * WaterNetNear();
	return gl_FragCoord.z;
}
#else
float WaterGoRound() {
	vec3 at = meshWorld;
	vec2 rest = meshRest;
	vec3 from = meshWorld - viewThere.Row.Eye.xyz;
	float far = length(from), near = rows.Rows.Reach.x;
	waterBall = smoothstep(near, 2.0 * near, far);
	bool bent = false;
	if (waterBall > 0.0) {
		vec3 met;
		if (!WaterOnBall(from / far, met) && waterBall > 0.5) discard;
		at = mix(at, met, waterBall);
		rest = mix(rest, RoundFrom(met, rows.Rows.Ball.x) + rows.Rows.Ball.zw, waterBall);
	}
	RoundPlace place = RoundPlaceAt(rest - rows.Rows.Ball.zw, rows.Rows.Ball.x);
	float share = WaterLakeShare(place.Up);
	if (share < LAKE_LEAST) discard;
	float level = rows.Rows.Ball.y;
	mat3 turn = mat3(FromLevel(vec3(1.0, 0.0, 0.0), place.Up), place.Up, FromLevel(vec3(0.0, 0.0, 1.0), place.Up));
#ifdef WATER_MOUTHS_LEAVE
	if (rows.Rows.Reach.z > 0.5 && rows.Rows.MouthLook.w > 0.0) {
		vec3 onward = transpose(turn) * (at - viewThere.Row.Eye.xyz);
		float further = WaterMouthsBend(rest, onward.xz, -onward.y);
		if (further < 0.0) discard;
		if (further > 0.0) {
			at += (at - viewThere.Row.Eye.xyz) * further;
			rest += onward.xz * further;
			level += onward.y * further;
			place = RoundPlaceAt(rest - rows.Rows.Ball.zw, rows.Rows.Ball.x);
			bent = true;
		}
	}
#endif
	WaterFrameAt(rest, level, place, turn);
	inWorld = transpose(mat3(waterThere)) * (at - waterThere[3].xyz);
	body.Row.Drying.w *= WaterNetNear();
	inRest = rest;
	inFlow.xyz = body.Row.Flow.xyz;
	inWater = vec3(WaterLakeCalm(share), body.Row.Place.w, level);
#ifdef WATER_ROUND_MOUTHS
	if (rows.Rows.MouthLook.w > 0.0) {
		WaterMouths mouths = WaterMouthsAt(rest, viewThere.Row.Eye.w);
#ifdef WATER_MOUTHS_LEAVE
		if (mouths.Gone > 0.99) discard;
		lakeGone = mouths.Gone;
		lakeUnder = mouths.Under;
#endif
		inChannel = vec4(mouths.Foam.xy, 0.0, mouths.Foam.z);
		inWater.x *= mouths.Waves;
		inFlow.xz += mouths.Flow;
		if (mouths.Own > 0.0) WaterMouthLook(body.Row, mouths.Own, mouths.Silt, mouths.Out);
		// Or the two would mirror other parts of the sky, and a pale river end in a dark sea.
		mouthNear = mouths.Own * (1.0 - mouths.Out);
		body.Row.Wind.xy *= mix(1.0, rows.Rows.MouthAbsorption.w, mouthNear);
	}
#endif
	if (waterBall <= 0.0 && !bent) return gl_FragCoord.z;
	vec4 clip = viewThere.Row.ViewProjection * vec4(at, 1.0);
	return clamp(clip.z / clip.w, 0.0, 1.0);
}
#endif
#endif

#endif
