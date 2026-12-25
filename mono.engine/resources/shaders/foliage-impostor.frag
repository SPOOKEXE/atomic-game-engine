#version 450
#extension GL_GOOGLE_include_directive : require

// Writes a plant's impostor into the planes its mesh would have written, so the
// lighting that follows cannot tell them apart.
#include "impostor-look.glsl"
#include "foliage-fade.glsl"
#include "foliage-surface.glsl"
#include "impostor-crown.glsl"

layout(location = 10) flat in vec3 inCrownScale;
layout(location = 11) flat in vec4 inCrownShift;
layout(location = 12) flat in vec3 inCrownShrink;
layout(location = 13) flat in vec3 inCrownSun;

layout(set = 3, binding = 0) uniform Material {
	mat4 ViewProjection;
	// Roughness, one to show that this is an impostor, and how much light passes through a leaf.
	vec4 Surface;
} material;

void main() {
	if (FoliageFaded(inFade)) discard;
	ImpostorHit hit = LookIntoImpostor();
	gl_FragDepth = ImpostorDepth(material.ViewProjection, ImpostorWorld(hit));
	vec2 light = ImpostorCrown(hit, inCrownScale, inCrownShift, inCrownShrink, inCrownSun);
	float through = material.Surface.z * hit.Traits.y;
	float sunlit =
		light.x * SpreadSun(dot(hit.Normal, ImpostorTurn(inTurn, inCrownSun)), hit.Together, through);
	WriteFoliage(
		ImpostorSeen(hit.Colour * mix(vec3(1.0), inTint, hit.Traits.w), material.Surface.y),
		hit.Normal,
		SpreadRoughness(material.Surface.x, hit.Together),
		min(hit.Traits.z, light.y),
		1.0 - sunlit,
		through,
		vec2(0.0)
	);
}
