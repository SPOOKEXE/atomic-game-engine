#version 450
#extension GL_GOOGLE_include_directive : require

#include "projection.glsl"

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outLinear;

layout(set = 2, binding = 0) uniform sampler2D depthImage;

layout(set = 3, binding = 0) uniform Pass {
	mat4 InverseViewProjection;
	mat4 LightViewProjection;
	// w: one over the distance straight ahead where the depth is the farthest.
	vec4 Planes;
	// xy: output pixels; zw: active depth rectangle within its allocation.
	vec4 Target;
	vec4 Direction;
	vec4 Ambient;
	vec4 OutdoorAmbient;
	vec4 Direct;
	vec4 Eye;
	vec4 CameraDepth;
	vec4 FogColour;
	// zw: `LensMiddle`.
	vec4 Fog;
	vec4 Shadow;
} pass;

void main() {
	ivec2 activeDepthSize = ivec2(round(vec2(textureSize(depthImage, 0)) * pass.Target.zw));
	bool samePixelGrid = all(equal(ivec2(pass.Target.xy), activeDepthSize));
	// A matching grid must not mix geometry depth into an adjacent clear pixel.
	float raw = samePixelGrid ? texelFetch(depthImage, ivec2(gl_FragCoord.xy), 0).r
		: texture(depthImage, inUv * pass.Target.zw).r;
	if (pass.Direction.w > 1.5) {
		outLinear = vec4(NothingDrawn(raw) ? 0.0 : 1.0);
		return;
	}
	float farPlane = pass.Planes.y;
	float linear = NothingDrawn(raw)
		? (pass.Direction.w > 0.5 ? 0.0 : farPlane)
		: CameraDepthAt(pass.InverseViewProjection, pass.CameraDepth, pass.Fog.zw, pass.Planes.w, inUv, raw);
	outLinear = vec4(linear);
}
