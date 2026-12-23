#version 450
#extension GL_GOOGLE_include_directive : require

// Writes a part's impostor into the planes `gbuffer.frag` writes.
#include "impostor-look.glsl"
#include "foliage-fade.glsl"

layout(location = 0) out vec4 outAlbedo;
layout(location = 1) out vec4 outNormal;
layout(location = 2) out vec4 outMaterial;
layout(location = 3) out vec4 outEmissive;
layout(location = 4) out uint outObjectId;
layout(location = 5) out uint outSemanticId;
layout(location = 6) out uint outPartId;
layout(location = 7) out vec2 outMeshUv;

layout(set = 3, binding = 0) uniform Material {
	mat4 ViewProjection;
	// Specular strength, and the share of its size a part that is still changing
	// over stands nearer the eye than its mesh, which is drawn below it. Last, one
	// to show that this is an impostor.
	vec4 Surface;
} material;

void main() {
	if (FoliageFaded(inFade)) discard;
	ImpostorHit hit = LookIntoImpostor();
	if (inFade != 0u) hit.Point += normalize(inEye.xyz) * material.Surface.y;
	gl_FragDepth = ImpostorDepth(material.ViewProjection, ImpostorWorld(hit));
	outAlbedo = vec4(ImpostorSeen(hit.Colour * inTint, material.Surface.z), 1.0);
	outNormal = vec4(hit.Normal * 0.5 + 0.5, 1.0);
	outMaterial = vec4(clamp(hit.Traits.x, 0.045, 1.0), hit.Traits.y, hit.Traits.z, material.Surface.x);
	outEmissive = vec4(0.0);
	outObjectId = inLabels.x;
	outSemanticId = inLabels.y;
	outPartId = inLabels.z;
	outMeshUv = vec2(0.0);
}
