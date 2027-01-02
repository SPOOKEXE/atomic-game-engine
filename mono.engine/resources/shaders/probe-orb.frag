#version 450
#extension GL_GOOGLE_include_directive : require

// One ball. For a light probe it is white and matt and lit by what the probe keeps of each side; one
// that stands inside of something, and so gives nothing, is red. For a reflection probe it is a mirror
// of its picture. Grey is one that has no picture yet.

#define ORB_SET 3
#include "probe-orb.glsl"
#include "probe-square.glsl"

layout(location = 0) in vec3 inWorld;
layout(location = 1) flat in vec3 inMiddle;
layout(location = 2) flat in uint inProbe;

layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D sceneDepth;
layout(set = 2, binding = 1) uniform sampler2D pictureImage;

// As tonemap.frag: a ball is drawn over the finished picture.
vec3 Shown(vec3 value) {
	value = max(value, vec3(0.0));
	value = clamp((value * (2.51 * value + 0.03)) / (value * (2.43 * value + 0.59) + 0.14), 0.0, 1.0);
	return pow(value, vec3(1.0 / 2.2));
}

void main() {
	float radius = orbs.Eye.w;
	vec3 ray = normalize(inWorld - orbs.Eye.xyz);
	vec3 toMiddle = inMiddle - orbs.Eye.xyz;
	float along = dot(toMiddle, ray);
	float beside = length(toMiddle - ray * along);
	// The derivative is taken before any discard, where it is defined.
	float coverage = clamp((radius - beside) / max(fwidth(beside), 1e-6) + 0.5, 0.0, 1.0);
	float into = sqrt(max(radius * radius - beside * beside, 0.0));
	vec3 met = orbs.Eye.xyz + ray * (along - into);
	vec3 normal = normalize(met - inMiddle);
	if (coverage <= 0.0) discard;
	if (orbs.Depth.z > 0.5) {
		float scene = texelFetch(sceneDepth, ivec2(gl_FragCoord.xy * orbs.Depth.xy), 0).r;
		vec4 clip = orbs.ViewProjection * vec4(met, 1.0);
		if (!NothingDrawn(scene) && Nearer(scene, clip.z / clip.w)) discard;
	}
	// Seen from the front, so that a ball without a picture is a ball.
	float facing = clamp(-dot(normal, ray), 0.0, 1.0);
	vec3 shown = vec3(0.15 + 0.35 * facing);
	if (orbs.First.w > 1.5) {
		vec2 square = ProbeSquare(reflect(ray, normal));
		vec4 kept = textureLod(pictureImage, (square * orbs.Picture.z + 1.0) * orbs.Picture.xy, 0.0);
		shown = Shown(kept.rgb * orbs.Sky.w + (1.0 - kept.a) * orbs.Sky.rgb);
	} else if (orbs.First.w > 0.5) {
		// `ProbePicture.hpp`: tiles of 8 texels and one round them.
		vec2 tile = vec2(mod(float(inProbe), orbs.Picture.z), floor(float(inProbe) / orbs.Picture.z)) * 10.0;
		vec4 kept = textureLod(pictureImage, (tile + 1.0 + ProbeSquare(normal) * 8.0) * orbs.Picture.xy, 0.0);
		shown = kept.a > 0.0 ? Shown(kept.rgb * orbs.Sky.w) : vec3(0.35 + 0.6 * facing, 0.04, 0.04);
	}
	outColour = vec4(shown, coverage);
}
