#version 450
#extension GL_GOOGLE_include_directive : require

// A box round the water line of one body, or one piece of a river, for
// `water-shore.frag` to find the wet band in.

#include "water-common.glsl"

layout(std430, set = 0, binding = 0) readonly buffer Sections {
	WaterSection Row[];
} sections;

layout(set = 1, binding = 0) uniform View {
	WaterView Row;
} view;
layout(set = 1, binding = 1) uniform Body {
	WaterBodyRow Row;
} body;

layout(location = 0) flat out int outPiece;

void main() {
	const int FACES[36] = int[36](0, 2, 1, 1, 2, 3, 4, 5, 6, 5, 7, 6, 0, 1, 4, 1, 5, 4, 2, 6, 3, 3, 6, 7, 0, 4, 2,
		2, 4, 6, 1, 3, 5, 3, 7, 5);
	int corner = FACES[gl_VertexIndex];
	vec3 unit = vec3(corner & 1, (corner >> 1) & 1, (corner >> 2) & 1);
	outPiece = int(body.Row.Rows.w) + gl_InstanceIndex;
	float rise = body.Row.Look.w + 1.0;
	vec3 world;
	if (int(body.Row.Extent.w) == WATER_RIVER) {
		WaterSection end = unit.z > 0.5 ? sections.Row[outPiece + 1] : sections.Row[outPiece];
		vec2 place = end.Centre.xz + end.Right.xy * (unit.x * 2.0 - 1.0) * (end.Centre.w + 1.0);
		// A little past the cut the fragment makes, so no pixel falls between two.
		place += vec2(end.Right.y, -end.Right.x) * (unit.z - 0.5) * 0.5;
		world = vec3(place.x, mix(end.Centre.y - end.Right.z - 0.5, end.Centre.y + rise, unit.y), place.y);
	} else {
		vec2 place = WaterToWorld(body.Row, (unit.xz * 2.0 - 1.0) * (body.Row.Extent.xy + 1.0));
		world = vec3(place.x, mix(body.Row.Place.y - body.Row.Place.w - 0.5, body.Row.Place.y + rise, unit.y), place.y);
	}
	gl_Position = view.Row.ViewProjection * vec4(world, 1.0);
}
