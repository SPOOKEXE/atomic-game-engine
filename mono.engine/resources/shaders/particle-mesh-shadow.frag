#version 450
#extension GL_GOOGLE_include_directive : require

// A mesh particle in the sun's map. It dissolves there as it does on screen.

layout(location = 1) in vec2 inTexCoord;
layout(location = 3) flat in vec4 inColour;

#include "particle-mesh-surface.glsl"

layout(set = 3, binding = 0) uniform Material {
	vec4 Colour;
	vec4 Surface;
} material;

void main() {
	float opacity = inColour.a * (material.Colour.a > 0.5 ? texture(colourMap, inTexCoord).a : 1.0);
	if (Dissolved(opacity, gl_FragCoord.xy)) discard;
}
