#version 450
#extension GL_GOOGLE_include_directive : require

// A picture built up to a size of its own, fitted to the view. Each side goes by itself:
// made smaller it is averaged over all a pixel covers, and made larger it is drawn through
// a Catmull-Rom curve held between the pixels next to it.

#include "temporal-common.glsl"

layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D image;

layout(set = 3, binding = 0) uniform Fit {
	// xy the size of the picture, zw the size it is shown at.
	vec4 Size;
} fit;

// `UpscaledSizeOf` makes no side more than eight times as long, which touches nine pixels
// of it, or ten where the edges do not meet.
const int MOST = 10;

struct Axis {
	int First, Count;
	float Weights[MOST];
};

Axis AxisOf(float pixel, float from, float to) {
	Axis axis;
	for (int tap = 0; tap < MOST; ++tap)
		axis.Weights[tap] = 0.0;
	float ratio = from / to;
	if (ratio > 1.0) {
		float low = pixel * ratio, high = low + ratio;
		axis.First = int(floor(low + 1e-3));
		axis.Count = clamp(int(ceil(high - 1e-3)) - axis.First, 1, MOST);
		for (int tap = 0; tap < axis.Count; ++tap) {
			float at = float(axis.First + tap);
			axis.Weights[tap] = max(min(high, at + 1.0) - max(low, at), 0.0) / ratio;
		}
		return axis;
	}
	float at = (pixel + 0.5) * ratio - 0.5, part = fract(at);
	axis.First = int(floor(at)) - 1;
	axis.Count = 4;
	axis.Weights[0] = part * (-0.5 + part * (1.0 - 0.5 * part));
	axis.Weights[1] = 1.0 + part * part * (-2.5 + 1.5 * part);
	axis.Weights[2] = part * (0.5 + part * (2.0 - 1.5 * part));
	axis.Weights[3] = part * part * (-0.5 + 0.5 * part);
	return axis;
}

void main() {
	vec2 pixel = floor(gl_FragCoord.xy);
	Axis across = AxisOf(pixel.x, fit.Size.x, fit.Size.z), down = AxisOf(pixel.y, fit.Size.y, fit.Size.w);
	ivec2 last = ivec2(fit.Size.xy) - 1;
	vec4 sum = vec4(0.0), least = vec4(1.0), most = vec4(0.0);
	float total = 0.0;
	for (int y = 0; y < down.Count; ++y)
		for (int x = 0; x < across.Count; ++x) {
			vec4 texel =
				texelFetch(image, clamp(ivec2(across.First + x, down.First + y), ivec2(0), last), 0);
			texel.rgb = Compress(texel.rgb);
			float weight = across.Weights[x] * down.Weights[y];
			sum += texel * weight;
			total += weight;
			// The negative ends of the curve may not ring past what the pixel lies between.
			if (across.Weights[x] > 0.0 && down.Weights[y] > 0.0) {
				least = min(least, texel);
				most = max(most, texel);
			}
		}
	sum = clamp(sum / total, least, most);
	outColour = vec4(Expand(sum.rgb), sum.a);
}
