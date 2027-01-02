#version 450
#extension GL_GOOGLE_include_directive : require

// `capture-sky.frag` for a world with round bodies.

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D spaceImage;

#define PLACE_SET 3
#define PLACE_BINDING 1
#include "engine-place-rows.glsl"
#include "planet-sky.glsl"

void main() {
	outColour = vec4(PlanetSkyColour(spaceImage, inUv), 1.0);
}
