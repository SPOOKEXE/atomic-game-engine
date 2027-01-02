#version 450
#extension GL_GOOGLE_include_directive : require

// The surface of a river of a round body. Its cross-sections are those of a flat one, laid out in a
// window of the ground (`water::LayRivers`), and here they are bent over the ball. What it hands over is
// of the window.

#include "water-common.glsl"
#include "water-round-rows.glsl"

layout(set = 0, binding = 0) uniform sampler2DArray shoreNow;
layout(set = 0, binding = 1) uniform sampler2DArray shoreLast;
layout(std430, set = 0, binding = 2) readonly buffer Sections {
	WaterSection Row[];
} sections;
layout(std430, set = 0, binding = 3) readonly buffer Cells {
	vec4 Row[];
} cells;

layout(set = 1, binding = 0) uniform View {
	WaterView Row;
} view;
layout(set = 1, binding = 1) uniform Body {
	WaterBodyRow Row;
} body;
layout(set = 1, binding = 2) uniform Waves {
	WaterRoundRows Rows;
} rows;

// It has no waves of the wind.
#define WATER_WAVE(index) WaterWave(vec4(0.0), vec4(0.0))
#include "engine-water.glsl"
#include "water-micro-normal.glsl"
#include "water-ribbon.glsl"

layout(location = 0) out vec3 outWorld;
layout(location = 1) out vec2 outRest;
layout(location = 2) out vec4 outFlow;
layout(location = 3) out vec3 outWater;
layout(location = 4) out vec3 outNormal;
layout(location = 5) out vec4 outChannel;
layout(location = 6) out float outWidth;
layout(location = 7) out vec3 outCarries;
layout(location = 8) out float outLuck;

void main() {
	WaterRibbon ribbon = WaterRibbonAt(gl_VertexIndex);
	outWorld = vec3(ribbon.Rest.x, ribbon.Surface, ribbon.Rest.y);
	outRest = ribbon.Rest;
	outFlow = vec4(body.Row.Flow.xyz + ribbon.Flow, ribbon.White);
	outWater = vec3(ribbon.Fade, ribbon.Depth, ribbon.Surface);
	outNormal = ribbon.Normal;
	outChannel = ribbon.Channel;
	outWidth = ribbon.Width;
	outCarries = ribbon.Carries;
	outLuck = ribbon.Luck;

	mat3 turn;
	RoundPlace place = WaterWindowAt(
		ribbon.Rest, rows.Rows.Ball.x, rows.Rows.LakeX.xyz, rows.Rows.LakeZ.xyz, rows.Rows.Window.xyz, turn);
	vec3 there = WaterRoundAt(place, ribbon.Surface);
	gl_Position = view.Row.ViewProjection * vec4(there, 1.0);
	vec3 toEye = view.Row.Eye.xyz - there;
	float away = max(length(toEye), 1e-3);
	float climbs = abs(dot(toEye, place.Up)) / away;
	float nearer = max(WaterRibbonNearer(outWorld, outNormal, climbs),
		WaterBedStands(away * rows.Rows.Reach.w, outNormal.y) / max(climbs, 0.03));
	if (nearer > 0.0) {
		vec4 moved = view.Row.ViewProjection * vec4(there + toEye * min(nearer / away, 0.5), 1.0);
		gl_Position.z = moved.z / moved.w * gl_Position.w;
	}
}
