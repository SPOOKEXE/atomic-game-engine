#version 450
#extension GL_GOOGLE_include_directive : require

// The depth of the nearest clear thing with a colour, at half the size of the picture, for the
// media in front of it to be marched to. See `ViewRecording::RecordHazeBefore`.
//
// A texel has the nearest of all pixels that will read it. Where there is none it is right before
// the eye, so that a march ends before it begins. Next to it is the depth of what the picture shows
// there, for the march to know how long the steps of the whole one are.

#include "scene-depth.glsl"

layout(location = 0) out vec4 outDepths;

layout(set = 2, binding = 0) uniform sampler2D takesImage;
layout(set = 2, binding = 1) uniform sampler2D depthImage;

void main() {
	ivec2 first = ivec2(gl_FragCoord.xy) * 2 - 1, last = textureSize(takesImage, 0) - 1;
	float nearest = 0.0;
	for (int index = 0; index < 9; ++index)
		nearest = min(nearest, texelFetch(takesImage, clamp(first + ivec2(index % 3, index / 3), ivec2(0), last), 0).a);
	float whole = texelFetch(depthImage, clamp(first + 1, ivec2(0), last), 0).r;
	outDepths = vec4(nearest < 0.0 ? FromLesserNearer(nearest) : DEPTH_NEAR, whole, 0.0, 1.0);
}
