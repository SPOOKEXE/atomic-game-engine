#version 450
#extension GL_GOOGLE_include_directive : require

// An impostor's shadow: its nearest baked surface, as the sun sees it.
#define IMPOSTOR_SHADOW
#include "impostor-look.glsl"

layout(set = 3, binding = 0) uniform Material { mat4 ViewProjection; } material;

void main() {
	ImpostorHit hit = LookIntoImpostor();
	gl_FragDepth = ImpostorDepth(material.ViewProjection, ImpostorWorld(hit));
}
