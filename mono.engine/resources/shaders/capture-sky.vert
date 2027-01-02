#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene-depth.glsl"

// `overlay.vert` at the far plane, so the depth test keeps only what nothing covered.

layout(location = 0) out vec2 outUv;

void main() {
	vec2 uv = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
	outUv = uv;
	gl_Position = vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, DEPTH_FAR, 1.0);
}
