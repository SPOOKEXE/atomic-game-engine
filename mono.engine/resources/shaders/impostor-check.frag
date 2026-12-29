#version 450
#extension GL_GOOGLE_include_directive : require

// The colour an impostor shows, stored as its atlas stores one, and how much of the pixel it
// covers. `ImpostorLibrary` decides from that which pixels are drawn.
#define IMPOSTOR_WHOLE
#include "impostor-look.glsl"

layout(location = 0) out vec4 outColour;

void main() {
	ImpostorHit hit = LookIntoImpostor();
	gl_FragDepth = gl_FragCoord.z;
	outColour = vec4(hit.Colour / IMPOSTOR_GAIN, hit.Coverage);
}
