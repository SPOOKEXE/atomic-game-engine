#version 450
#extension GL_GOOGLE_include_directive : require

// Lays the half-resolution media `volume.frag` marched over the lit image.
//
// Texel (i, j) of the media image holds the full-size pixel (2i, 2j), so that
// pixel takes it unchanged and the others blend their two or four neighbours.
// A neighbour is weighted by its bilinear share and by how close its view-ray
// length is to this pixel's, so fog in front of a silhouette does not bleed
// onto the surface behind it, nor the reverse.

#include "projection.glsl"

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D mediumImage;
layout(set = 2, binding = 1) uniform sampler2D litImage;
layout(set = 2, binding = 2) uniform sampler2D depthImage;

layout(set = 3, binding = 0) uniform Pass {
	mat4 InverseViewProjection;
	mat4 LightViewProjection;
	vec4 Planes;
	vec4 Target;
	vec4 Direction;
	vec4 Ambient;
	vec4 OutdoorAmbient;
	vec4 Direct;
	vec4 Eye;
} pass;

// How far the view ray of full-size pixel `pixel` runs before it meets the scene.
float RayLength(ivec2 pixel) {
	vec2 uv = (vec2(pixel) + 0.5) / pass.Target.xy;
	vec3 surface = WorldAtHardwareDepth(pass.InverseViewProjection, uv, texelFetch(depthImage, pixel, 0).r);
	return length(surface - RayOrigin(pass.InverseViewProjection, uv, pass.Eye.xyz));
}

void main() {
	vec4 base = texture(litImage, inUv);
	ivec2 pixel = ivec2(gl_FragCoord.xy);
	ivec2 texel = pixel >> 1;
	ivec2 odd = pixel & 1;
	ivec2 last = textureSize(mediumImage, 0) - 1;
	vec4 medium;
	if (odd == ivec2(0)) {
		medium = texelFetch(mediumImage, texel, 0);
	} else {
		float centre = RayLength(pixel);
		vec4 total = vec4(0.0);
		float weights = 0.0;
		for (int y = 0; y <= odd.y; y++) {
			for (int x = 0; x <= odd.x; x++) {
				ivec2 sampleTexel = min(texel + ivec2(x, y), last);
				// Relative difference, so the tolerance scales with distance.
				float difference = abs(RayLength(sampleTexel * 2) - centre) / max(centre, 1e-3);
				float weight = 1.0 / (1e-3 + difference);
				total += texelFetch(mediumImage, sampleTexel, 0) * weight;
				weights += weight;
			}
		}
		medium = total / weights;
	}
	outColour = vec4(base.rgb * medium.a + medium.rgb, base.a);
}
