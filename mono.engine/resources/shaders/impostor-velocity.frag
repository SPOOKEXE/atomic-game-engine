#version 450
#extension GL_GOOGLE_include_directive : require

// How far what an impostor shows went since the last frame, as `velocity.frag`
// writes it.
#include "impostor-look.glsl"
#include "foliage-fade.glsl"
#include "screen-motion.glsl"

// Where the instance was.
layout(location = 10) flat in vec3 inBeforeCentre;
layout(location = 11) flat in vec3 inBeforeHalf;
layout(location = 12) flat in vec4 inBeforeTurn;
layout(location = 13) in vec3 inBeforeLean;

layout(location = 0) out vec2 outVelocity;

layout(set = 3, binding = 0) uniform Material {
	// What the depth was drawn with, then this frame's camera and the last one's,
	// neither jittered.
	mat4 Drawn;
	mat4 Current;
	mat4 Previous;
} material;

void main() {
	// A part changes over by pixels and a plant by clumps. Mesh and impostor go the same way, so only
	// what neither pattern shows is left out.
	if (inFade != 0u && FoliageFaded(inFade) && FoliagePieceFaded(inFade, FoliageClumpLot(inPoint, 7.0))) discard;
	ImpostorHit hit = LookIntoImpostor();
	vec3 world = ImpostorWorld(hit);
	// Pulled a little nearer than the same surface already lies in the depth.
	gl_FragDepth = FartherOf(PulledNearer(ImpostorDepth(material.Drawn, world)), gl_FragCoord.z);
	vec3 before = inBeforeCentre + ImpostorTurn(inBeforeTurn, hit.Point * inBeforeHalf) + inBeforeLean;
	outVelocity = ScreenMotion(material.Current * vec4(world, 1.0), material.Previous * vec4(before, 1.0));
}
