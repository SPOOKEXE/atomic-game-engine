#version 450
#extension GL_GOOGLE_include_directive : require

// An impostor seen from a direction none of its views was baked from, one column
// of the picture for each instance. `ImpostorLibrary` compares the picture with
// the mesh's own.
#include "impostor-square.glsl"

// The columns, and the way to the flat eye of each.
layout(set = 1, binding = 0) uniform Check {
	vec4 Columns;
	vec4 Eyes[16];
} check;

void main() {
	vec3 forward = check.Eyes[gl_InstanceIndex].xyz, right, up;
	ImpostorBasis(forward, right, up);
	int corner = gl_VertexIndex < 3 ? gl_VertexIndex : 6 - gl_VertexIndex;
	vec2 at = vec2(corner == 1 || corner == 3 ? 1.0 : -1.0, corner >= 2 ? 1.0 : -1.0);
	outPoint = forward + right * at.x + up * at.y;
	outEye = vec4(forward, 0.0);
	outTint = vec3(1.0);
	outFade = 0u;
	outCentre = look.Centre.xyz;
	outHalf = look.Half.xyz;
	outTurn = vec4(0.0, 0.0, 0.0, 1.0);
	outShrink = vec3(1.0);
	outLean = vec3(0.0);
	outLabels = uvec3(0u);
	outThin = 0.0;
	float left = (float(gl_InstanceIndex) + at.x * 0.5 + 0.5) / check.Columns.x;
	gl_Position = vec4(left * 2.0 - 1.0, at.y, 0.0, 1.0);
}
