#version 450

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D sourceImage;

// What a sampler reads from the largest level, scaled to the viewport. Clamped here because
// the content sampler repeats, which would bleed one edge into the other.
void main() {
	vec2 halfTexel = 0.5 / vec2(textureSize(sourceImage, 0));
	outColour = textureLod(sourceImage, clamp(inUv, halfTexel, 1.0 - halfTexel), 0.0);
}
