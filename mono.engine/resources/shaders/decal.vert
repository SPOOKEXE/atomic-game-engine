#version 450
#extension GL_GOOGLE_include_directive : require

// A projected decal's box. Its far faces are drawn, so it still covers its pixels
// with the camera inside it. See `render/src/nodes/DecalNodes.cpp`.

#include "decal.glsl"

layout(set = 0, binding = 0, std430) readonly buffer Decals {
	DecalRow rows[];
} decals;

layout(set = 1, binding = 0) uniform Batch {
	// Takes a point relative to the eye.
	mat4 EyeViewProjection;
	vec4 Eye;
	// x: the batch's first row.
	uvec4 First;
} batch;

layout(location = 0) flat out uint outRow;

void main() {
	// Each face's corners, counter-clockwise from outside. A corner's bits are its
	// x, y and z sides.
	const uint faces[24] = uint[](
		1u, 3u, 7u, 5u, 0u, 4u, 6u, 2u, 2u, 6u, 7u, 3u,
		0u, 1u, 5u, 4u, 4u, 5u, 7u, 6u, 0u, 2u, 3u, 1u
	);
	const int corners[6] = int[](0, 1, 2, 0, 2, 3);
	uint corner = faces[(gl_VertexIndex / 6) * 4 + corners[gl_VertexIndex % 6]];
	vec3 side = vec3(corner & 1u, (corner >> 1u) & 1u, (corner >> 2u) & 1u) * 2.0 - 1.0;

	outRow = batch.First.x + uint(gl_InstanceIndex);
	DecalRow row = decals.rows[outRow];
	vec3 place = row.Centre.xyz - batch.Eye.xyz + row.AxisX.xyz * (row.AxisX.w * side.x) +
		row.AxisY.xyz * (row.AxisY.w * side.y) + row.AxisZ.xyz * ((row.AxisZ.w + DecalSlack(row)) * side.z);
	gl_Position = batch.EyeViewProjection * vec4(place, 1.0);
}
