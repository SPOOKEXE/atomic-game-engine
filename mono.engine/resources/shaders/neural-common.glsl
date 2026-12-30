// What the passes of the engine's own network share. They run in this order, the
// `temporal-hints.comp` of the temporal upscaler before them:
//
//   neural-gather   fetches what the last frame left, moved to where each surface is
//                   now, and lays what the network reads beside it
//   neural-first    the network's first layer
//   neural-middle   its second
//   neural-resolve  its last, and the picture made with the weights it answers
//
// The network sees four output pixels at once for each drawn one, so the picture is
// always twice as wide and as high as the scene was drawn.

#include "temporal-common.glsl"
#include "neural-size.glsl"

layout(local_size_x = 8, local_size_y = 8) in;

layout(set = 2, binding = 0) uniform Neural {
	// xy the drawn size.
	ivec4 Drawn;
	// xy the jitter in drawn pixels, z 1 with a history.
	vec4 Jitter;
	// This frame's clip space to the last one's, neither jittered.
	mat4 Reprojection;
	// x the height of a drawn pixel a metre away.
	vec4 Eye;
} neural;

// Bright samples count for less in a mean, but not by as much as in the temporal
// upscaler: a colour of `RANGE` is halved there.
vec3 Weighed(vec3 colour) {
	colour = min(max(colour, vec3(0.0)), vec3(65000.0));
	return colour / (1.0 + max(colour.r, max(colour.g, colour.b)) / RANGE);
}

vec3 Unweighed(vec3 colour) {
	colour = clamp(colour, vec3(0.0), vec3(RANGE));
	return colour / max(1.0 - max(colour.r, max(colour.g, colour.b)) / RANGE, 1.0 / 65000.0);
}

// The output pixel `spot`, 0 to 3, of a drawn one.
ivec2 PixelOf(ivec2 cell, int spot) {
	return 2 * cell + ivec2(spot & 1, spot >> 1);
}

// Whether a place in the last picture was on it.
bool OnPicture(vec2 uv) {
	return neural.Jitter.z > 0.5 && all(greaterThanEqual(uv, vec2(0.0))) &&
		   all(lessThanEqual(uv, vec2(1.0)));
}
