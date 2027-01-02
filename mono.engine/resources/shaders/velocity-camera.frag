#version 450
#extension GL_GOOGLE_include_directive : require

// How far the camera's own motion moved each pixel since the last frame, as a
// part of the image, right and down. The sky is a surface at the far depth, so
// turning the camera moves it too.

#include "projection.glsl"

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec2 outVelocity;

layout(set = 2, binding = 0) uniform sampler2D depthImage;

layout(set = 3, binding = 0) uniform CameraVelocity {
	// This frame's clip space to the last one's, neither jittered.
	mat4 Reprojection;
	// xy the jitter as a part of the image.
	vec4 Jitter;
} camera;

void main() {
	// By texel: the depth target is often larger than the picture in its corner.
	float depth = texelFetch(depthImage, ivec2(gl_FragCoord.xy), 0).r;
	vec2 uv = inUv - camera.Jitter.xy;
	vec4 before = camera.Reprojection * vec4(ClipCoordinates(uv), depth, 1.0);
	if (before.w <= 1e-9) {
		outVelocity = vec2(2.0);
		return;
	}
	vec2 ndc = before.xy / before.w;
	outVelocity = uv - vec2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
}
