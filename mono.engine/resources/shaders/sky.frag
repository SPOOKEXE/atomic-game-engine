#version 450
#extension GL_GOOGLE_include_directive : require

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D litImage;
layout(set = 2, binding = 1) uniform sampler2D depthImage;
layout(set = 2, binding = 2) uniform sampler2D environmentImage;

#include "projection.glsl"
#include "sky.glsl"

void main() {
	vec4 lit = texture(litImage, inUv);
	float depth = texture(depthImage, inUv * pass.Target.zw).r;
	float behind = NothingDrawn(depth) ? 1.0 : 0.0;
	if (behind < 0.5 && pass.Fog.y > 0.0) {
		vec4 seen = pass.ClipToScene * vec4(inUv.x * 2.0 - 1.0, 1.0 - inUv.y * 2.0, depth, 1.0);
		behind = smoothstep(pass.Fog.x, pass.Fog.y, length(seen.xyz / seen.w));
	}
	if (pass.Fog.w < 0.5 || behind <= 0.0) {
		outColour = lit;
		return;
	}
	if (pass.Fog.w > 1.5) {
		outColour = vec4(0.0);
		return;
	}

	outColour = vec4(mix(lit.rgb, SkyColour(environmentImage, inUv), behind), lit.a);
}
