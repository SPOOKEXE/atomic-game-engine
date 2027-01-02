#version 450
#extension GL_GOOGLE_include_directive : require

// Writes a mesh particle's surface into the planes `gbuffer.frag` writes.

layout(location = 0) in vec3 inNormal;
layout(location = 1) in vec2 inTexCoord;
layout(location = 2) in vec3 inWorld;
layout(location = 3) flat in vec4 inColour;

layout(location = 0) out vec4 outAlbedo;
layout(location = 1) out vec4 outNormal;
layout(location = 2) out vec4 outMaterial;
layout(location = 3) out vec4 outEmissive;
layout(location = 4) out uint outObjectId;
layout(location = 5) out uint outSemanticId;
layout(location = 6) out uint outPartId;
layout(location = 7) out vec2 outMeshUv;

#include "particle-mesh-surface.glsl"

layout(set = 3, binding = 0) uniform Material {
	// The mesh run's own colour. a: 1 when `colourMap` is this run's.
	vec4 Colour;
	// Roughness, metalness and how brightly the particle's colour glows.
	vec4 Surface;
} material;

void main() {
	vec3 colour = inColour.rgb * material.Colour.rgb;
	float opacity = inColour.a;
	if (material.Colour.a > 0.5) {
		vec4 texel = texture(colourMap, inTexCoord);
		colour *= texel.rgb;
		opacity *= texel.a;
	}
	if (Dissolved(opacity, gl_FragCoord.xy)) discard;
	outAlbedo = vec4(colour, 1.0);
	outNormal = vec4(normalize(inNormal) * 0.5 + 0.5, 1.0);
	outMaterial = vec4(clamp(material.Surface.x, 0.045, 1.0), material.Surface.y, 1.0, 0.5);
	outEmissive = vec4(colour * material.Surface.z, 0.0);
	outObjectId = 0u;
	outSemanticId = 0u;
	outPartId = 0u;
	outMeshUv = inTexCoord;
}
