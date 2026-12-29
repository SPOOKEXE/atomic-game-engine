#version 450
#extension GL_GOOGLE_include_directive : require

// How far a plant the wind moves went since the last frame, as `velocity.frag`
// writes it. The holes and the fade are `foliage.frag`'s, so a pixel that shows
// what stands behind keeps the motion of that.
layout(location = 0) in vec4 inCurrent;
layout(location = 1) in vec4 inPrevious;
layout(location = 2) in vec2 inTexCoord;
layout(location = 3) flat in uint inFade;
layout(location = 4) flat in vec3 inSkin;

#include "foliage-cutout.glsl"
#include "screen-motion.glsl"

layout(location = 0) out vec2 outVelocity;

void main() {
	bool hole = FoliageCutOut(inTexCoord, inSkin);
	if (hole || FoliageGone(inFade, inSkin)) discard;
	outVelocity = ScreenMotion(inCurrent, inPrevious);
}
