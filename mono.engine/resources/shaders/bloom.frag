#version 450

// The bright parts of a picture, spread: gathered into an image of half the size,
// halved until the spread is a few pixels wide there, blurred, and enlarged again.
// `RecordNodeBloom` runs the steps and `PlanBloom` says how many.

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D sourceImage;
layout(set = 3, binding = 0, std140) uniform Bloom {
	// x: which step, y: threshold, z: the blur's deviation in pixels of the image read,
	// w: how much smaller than what is drawn the image read is.
	vec4 settings;
	// xy: size of the part of the image that is read, zw: one of its pixels in UV space.
	vec4 source;
} bloom;

#include "bloom-threshold.glsl"

const int GATHER = 0, HALVE = 1, ACROSS = 2, DOWN = 3;

// The image read at a place in its own pixels, never past the part in use. It stops a
// little short of the last pixel's middle: there the filter still takes the pixel beyond
// with a weight of zero, nothing was ever drawn in it, and zero times NaN is NaN, which
// the blur then spreads over the edge of the picture.
vec3 Read(vec2 at) {
	vec2 within = min(max(at, vec2(0.5)), bloom.source.xy - 0.5 - 1.0 / 64.0);
	return textureLod(sourceImage, within * bloom.source.zw, 0.0).rgb;
}

// Each pixel gives the same share to the smaller image wherever it lies, so a point
// that moves neither brightens nor jumps. Taken pixel by pixel, because the threshold
// asks how bright a pixel is and not how bright it is among its neighbours.
vec3 Gather() {
	const vec4 weights = vec4(0.125, 0.375, 0.375, 0.125);
	ivec2 first = ivec2(gl_FragCoord.xy) * 2 - 1, last = ivec2(bloom.source.xy) - 1;
	vec3 sum = vec3(0.0);
	for (int y = 0; y < 4; ++y)
		for (int x = 0; x < 4; ++x) {
			vec3 colour = texelFetch(sourceImage, clamp(first + ivec2(x, y), ivec2(0), last), 0).rgb;
			sum += LightOver(min(colour, vec3(65000.0)), bloom.settings.y) * weights[x] * weights[y];
		}
	return sum;
}

// The same shares, two pixels to a tap.
vec3 Halve() {
	vec2 at = gl_FragCoord.xy * 2.0;
	return 0.25 * (Read(at + vec2(-0.75, -0.75)) + Read(at + vec2(0.75, -0.75)) +
		Read(at + vec2(-0.75, 0.75)) + Read(at + vec2(0.75, 0.75)));
}

vec3 Blur(vec2 direction) {
	vec3 sum = Read(gl_FragCoord.xy);
	float weights = 1.0, narrow = -0.5 / max(bloom.settings.z * bloom.settings.z, 1e-4);
	for (float reach = 1.0; reach < 8.0; reach += 2.0) {
		float first = exp(narrow * reach * reach), second = exp(narrow * (reach + 1.0) * (reach + 1.0));
		float both = first + second;
		if (both < 1e-6) break;
		vec2 offset = direction * (reach + second / both);
		sum += (Read(gl_FragCoord.xy + offset) + Read(gl_FragCoord.xy - offset)) * both;
		weights += 2.0 * both;
	}
	return sum / weights;
}

// A cubic B-spline, which shows nothing of the small image's pixels.
vec3 Enlarge() {
	vec2 at = gl_FragCoord.xy / bloom.settings.w - 0.5;
	vec2 whole = floor(at), part = at - whole, rest = 1.0 - part;
	vec2 w0 = rest * rest * rest / 6.0, w3 = part * part * part / 6.0;
	vec2 w1 = 2.0 / 3.0 - part * part * (1.0 - 0.5 * part);
	vec2 low = w0 + w1, high = 1.0 - low;
	vec2 before = whole - 0.5 + w1 / low, after = whole + 1.5 + w3 / high;
	return (Read(vec2(before.x, before.y)) * low.x + Read(vec2(after.x, before.y)) * high.x) * low.y +
		(Read(vec2(before.x, after.y)) * low.x + Read(vec2(after.x, after.y)) * high.x) * high.y;
}

void main() {
	int step = int(bloom.settings.x);
	vec3 light = step == GATHER ? Gather()
		: step == HALVE ? Halve()
		: step == ACROSS ? Blur(vec2(1.0, 0.0))
		: step == DOWN ? Blur(vec2(0.0, 1.0))
		: Enlarge();
	outColour = vec4(light, 1.0);
}
