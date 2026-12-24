#version 450
#extension GL_GOOGLE_include_directive : require

// Fills one adornment quad, hidden where the scene is nearer unless it draws
// over the world.
//
// The scene depth is sampled rather than attached: this pass runs on the
// finished display image, which need not be the size the depth was drawn at.

#include "projection.glsl"

layout(location = 0) in vec4 inColour;
// x: signed distance from the line's axis. y: where its edge is.
layout(location = 1) in vec2 inEdge;
layout(location = 2) flat in uint inAlwaysOnTop;

layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D sceneDepth;

layout(set = 3, binding = 0) uniform Pass {
	// xy: depth texels per target pixel. z: 1 when there is a depth to test.
	vec4 Depth;
} pass;

void main() {
	// The derivative is taken before any discard, where it is defined.
	float onePixel = max(fwidth(inEdge.x), 1e-6);
	if (inAlwaysOnTop == 0u && pass.Depth.z > 0.5) {
		float scene = texelFetch(sceneDepth, ivec2(gl_FragCoord.xy * pass.Depth.xy), 0).r;
		if (!NothingDrawn(scene) && Nearer(scene, gl_FragCoord.z)) discard;
	}
	float coverage = clamp((inEdge.y - abs(inEdge.x)) / onePixel + 0.5, 0.0, 1.0);
	outColour = vec4(inColour.rgb, inColour.a * coverage);
}
