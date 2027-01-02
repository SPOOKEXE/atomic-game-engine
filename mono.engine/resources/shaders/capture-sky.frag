#version 450
#extension GL_GOOGLE_include_directive : require

// The sky inside the picture of a mirror or a doorway, drawn in the picture's own pass
// once its opaque things are in, before anything blends over it.

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D environmentImage;

#include "sky.glsl"

void main() {
	outColour = vec4(SkyColour(environmentImage, inUv), 1.0);
}
