#version 450
#extension GL_GOOGLE_include_directive : require

// Writes a plant's impostor into the planes its mesh would have written, so the
// lighting that follows cannot tell them apart.
#include "impostor-look.glsl"
#include "foliage-fade.glsl"
#include "foliage-surface.glsl"

layout(set = 3, binding = 0) uniform Material {
	mat4 ViewProjection;
	// Roughness, one to show that this is an impostor, and how much light passes through a leaf.
	vec4 Surface;
} material;

void main() {
	if (FoliageFaded(inFade)) discard;
	ImpostorHit hit = LookIntoImpostor();
	gl_FragDepth = ImpostorDepth(material.ViewProjection, ImpostorWorld(hit));
	WriteFoliage(
		ImpostorSeen(hit.Colour * mix(vec3(1.0), inTint, hit.Traits.w), material.Surface.y),
		hit.Normal,
		material.Surface.x,
		hit.Traits.z,
		material.Surface.z * hit.Traits.y,
		vec2(0.0)
	);
}
