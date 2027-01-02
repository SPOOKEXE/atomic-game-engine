// The images one view of an impostor is baked into. An empty pixel keeps the
// clear value, which is what no coverage looks like.
#include "impostor-common.glsl"

layout(location = 0) out vec4 outColour;
layout(location = 1) out vec4 outSurface;
layout(location = 2) out vec4 outTraits;

// `depth` is the pixel's, from nought at the front of the sphere to one behind it.
void WriteImpostor(vec3 colour, vec3 normal, float depth, vec4 traits) {
	outColour = vec4(clamp(colour / IMPOSTOR_GAIN, 0.0, 1.0), 1.0);
	outSurface = vec4(normalize(normal) * 0.5 + 0.5, 1.0 - depth);
	outTraits = clamp(traits, 0.0, 1.0);
}
