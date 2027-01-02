#version 450

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D colourImage;
layout(set = 2, binding = 1) uniform sampler2D linearDepthImage;
layout(set = 3, binding = 0, std140) uniform LightingEffects {
	// x: the linear-depth clear value, which is the view far plane.
	vec4 depthOfField;
	// x: intensity, y: HDR threshold, z: radius in pixels, w: how much is left of the shafts of a
	// sun outside the frame.
	vec4 godRays;
	// xy: projected sun UV, zw: one target pixel in UV space.
	vec4 target;
} effects;

#include "bloom-threshold.glsl"

void main() {
	vec4 source = texture(colourImage, inUv);
	if (effects.godRays.x <= 0.0 || effects.godRays.z <= 0.0 || effects.godRays.w <= 0.0) {
		outColour = source;
		return;
	}

	vec2 toSun = effects.target.xy - inUv;
	float rayLength = length(toSun);
	vec2 direction = rayLength > 0.0001 ? toSun / rayLength : vec2(0.0);
	float sampleLength = min(rayLength, effects.godRays.z * max(effects.target.z, effects.target.w));
	// A sample every two pixels: wider apart, each draws the outline of what stands before the sky
	// again beside the last one's.
	float pixels = length(direction * sampleLength / effects.target.zw);
	int samples = int(clamp(ceil(pixels * 0.5), 8.0, 64.0));
	vec3 shafts = vec3(0.0);
	for (int sampleIndex = 0; sampleIndex < samples; ++sampleIndex) {
		float fraction = (float(sampleIndex) + 0.5) / float(samples);
		vec2 sampleUv = inUv + direction * sampleLength * fraction;
		// Nothing is known of what lies outside the frame.
		if (any(notEqual(sampleUv, clamp(sampleUv, vec2(0.0), vec2(1.0))))) break;
		// Dedicated effect graphs may clear depth to zero, while the standard
		// linear-depth pass clears it to the view far plane. Both mean sky; an
		// in-range value is opaque and blocks the sampled radiance.
		float depth = textureLod(linearDepthImage, sampleUv, 0.0).r;
		if (depth > 0.0 && depth < effects.depthOfField.x - 0.001) continue;
		// Falls to nothing at the end of the reach, or a bright sun ends there in a line.
		float share = 2.25 * (1.0 - fraction) * (1.0 - fraction);
		shafts += LightOver(textureLod(colourImage, sampleUv, 0.0).rgb, effects.godRays.y) * share;
	}
	outColour = vec4(source.rgb + shafts * effects.godRays.x * effects.godRays.w / float(samples), source.a);
}
