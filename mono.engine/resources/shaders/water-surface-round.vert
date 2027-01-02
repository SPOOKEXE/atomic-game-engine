#version 450
#extension GL_GOOGLE_include_directive : require

// The surface of a sea or a lake round a ball: the same grid as `water-surface.vert`, bent over the
// ball. Far off its triangles are flat over kilometres, so it stands a little too high there and
// `water-round.glsl` finds the water behind each pixel by itself.

#include "water-common.glsl"
#include "water-round-rows.glsl"

layout(set = 0, binding = 0) uniform sampler2DArray shoreNow;
layout(set = 0, binding = 1) uniform sampler2DArray shoreLast;
layout(std430, set = 0, binding = 2) readonly buffer Sections {
	vec4 Row[];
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

struct WaterWaveRows {
	WaterWaveRow Row[WATER_MAXIMUM_WAVES];
} waves;

#define WATER_WAVE(index) WaterWave(waves.Row[index].Shape, waves.Row[index].Motion)
#include "engine-water.glsl"
#include "water-lake-mask.glsl"
#include "water-mouth.glsl"

// In the frame of the anchor, and where that rests in the pattern of ripples and foam.
layout(location = 0) out vec3 outWorld;
layout(location = 1) out vec2 outRest;

float Stretched(float unit, vec2 stretch) {
	if (stretch.y < 1e-3) return unit * stretch.x;
	return sign(unit) * stretch.x * (exp(abs(unit) * stretch.y) - 1.0);
}

void main() {
	int side = int(body.Row.Grid.z) + 1;
	vec2 unit = vec2(gl_VertexIndex % side, gl_VertexIndex / side) / body.Row.Grid.z * 2.0 - 1.0;
	vec2 next = unit + 2.0 / body.Row.Grid.z * mix(vec2(-1.0), vec2(1.0), lessThan(unit, vec2(0.0)));
	vec2 off = vec2(Stretched(unit.x, body.Row.Stretch.xy), Stretched(unit.y, body.Row.Stretch.zw));
	vec2 near = vec2(Stretched(next.x, body.Row.Stretch.xy), Stretched(next.y, body.Row.Stretch.zw));
	float spacing = max(abs(off.x - near.x), abs(off.y - near.y));
	// The corners of the square come in to the circle that the horizon is.
	float far = length(off);
	if (far > rows.Rows.Reach.y) off *= rows.Rows.Reach.y / far;
	vec2 rest = body.Row.Grid.xy + off;

	float radius = rows.Rows.Ball.x, level = rows.Rows.Ball.y;
	RoundPlace place = RoundPlaceAt(rest - rows.Rows.Ball.zw, radius);
	int count = int(body.Row.Flow.w);
	for (int index = 0; index < count; index++) waves.Row[index] = WaterRoundRow(rows.Rows.Row[index], radius, place, rest);
	vec3 offset = WaterWaves(rest, count, WaterLakeCalm(WaterLakeShare(place.Up)) * WaterMouthsCalm(rest), spacing).Offset;
	// So much a triangle this wide sags in its middle.
	float bent = 0.75 * spacing / radius;
	offset.y += (radius + level) * 0.5 * bent * bent;
	outWorld = WaterRoundAt(place, level) + FromLevel(offset, place.Up);
	outRest = rest;
	gl_Position = view.Row.ViewProjection * vec4(outWorld, 1.0);
}
