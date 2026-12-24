#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene-depth.glsl"

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D imageTexture;

layout(set = 3, binding = 0) uniform ImageUniforms {
	// x spreads one channel over three, y turns the colours round, z is the `nearShare` of
	// `DepthGrey` for a depth of the scene and nought for any other image.
	vec4 channelMode;
} image;

void main() {
	vec4 sampled = texture(imageTexture, inUv);
	if (image.channelMode.z != 0.0) sampled.r = DepthGrey(sampled.r, image.channelMode.z);
	vec4 colour = image.channelMode.x > 0.5 ? vec4(sampled.rrr, 1.0) : sampled;
	outColour = image.channelMode.y > 0.5 ? vec4(vec3(1.0) - colour.rgb, colour.a) : colour;
}
