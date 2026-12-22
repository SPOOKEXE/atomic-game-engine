#version 450
#extension GL_GOOGLE_include_directive : require

// How far a plant the wind moves went since the last frame, as `velocity.frag`
// writes it. The holes and the fade are `foliage.frag`'s, so a pixel that shows
// what stands behind keeps the motion of that.
layout(location = 0) in vec4 inCurrent;
layout(location = 1) in vec4 inPrevious;
layout(location = 2) in vec2 inTexCoord;
layout(location = 3) flat in uint inFade;

#include "foliage-cutout.glsl"
#include "foliage-fade.glsl"
#include "screen-motion.glsl"

layout(location = 0) out vec2 outVelocity;

void main() {
	if (FoliageFaded(inFade) || FoliageSample(inTexCoord).a < material.Surface.y) discard;
	outVelocity = ScreenMotion(inCurrent, inPrevious);
}
