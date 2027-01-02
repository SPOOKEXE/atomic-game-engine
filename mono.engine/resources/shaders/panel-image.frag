#version 450

// An image of an editor panel whose texture the device decodes from sRGB. The panels are
// blended as encoded colours, so it is encoded again. `interface.frag` does the same for a
// game's own images.

layout(location = 0) in vec2 inUv;
layout(location = 1) in vec4 inColour;

layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D image;

vec3 encodeSRGB(vec3 linear) {
	return mix(
		12.92 * linear,
		1.055 * pow(max(linear, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055,
		greaterThan(linear, vec3(0.0031308))
	);
}

void main() {
	const vec4 sampled = texture(image, inUv);
	outColour = inColour * vec4(encodeSRGB(sampled.rgb), sampled.a);
}
