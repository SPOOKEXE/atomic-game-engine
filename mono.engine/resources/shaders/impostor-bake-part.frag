#version 450
#extension GL_GOOGLE_include_directive : require

// A covered pixel of a part's view, from the material `gbuffer.frag` would have
// read. The instance's own tint is left out, because it is multiplied in where
// the impostor is drawn: `inColour` is the paint of the mesh alone.
layout(location = 0) in vec3 inNormal;
layout(location = 1) in vec4 inColour;
layout(location = 4) in vec2 inTexCoord;
layout(location = 5) in vec3 inWorldPosition;
layout(location = 6) flat in uint inAppearance;
layout(location = 7) flat in vec3 inSurfaceColour;
layout(location = 9) flat in uvec2 inFeaturePolicy;

// DrawSlots binds the renderer's complete material table for every material
// pipeline. Keeping the same binding layout makes SurfaceAppearance data flow
// through the deferred path without a second material binding convention.
layout(set = 2, binding = 0) uniform sampler2D shadowMap;
layout(set = 2, binding = 1) uniform sampler2D surfaceMap;
layout(set = 2, binding = 2) uniform sampler2D colourMap;
layout(set = 2, binding = 3) uniform sampler2D beamMap;
layout(set = 2, binding = 4) uniform sampler2D normalMap;
layout(set = 2, binding = 5) uniform sampler2D roughnessMap;
layout(set = 2, binding = 6) uniform sampler2D occlusionMap;
layout(set = 2, binding = 7) uniform sampler2D emissiveMap;
layout(set = 2, binding = 8) uniform sampler2D heightMap;
layout(set = 2, binding = 9) uniform sampler2D metalnessMap;
layout(set = 2, binding = 10) uniform sampler2D packedPbrMap;

layout(set = 3, binding = 0) uniform Lighting {
	// The rows that take a normal in the world back to the mesh's own.
	vec4 MeshNormalX;
	vec4 MeshNormalY;
	vec4 MeshNormalZ;
	vec4 Flags;
	vec4 BaseColour;
	vec4 Surface;
	vec4 Material;
	vec4 Flipbook;
	vec4 Mirror;
	vec4 PaneNormal;
	vec4 OutdoorAmbient;
	vec4 FogColour;
	vec4 Fog;
	vec4 Eye;
	vec4 MaterialExtra;
	uvec4 RenderFeatures;
	vec4 PackedPbrChannels;
} lighting;

float PackedPbrValue(vec2 uv, float channel) {
	return texture(packedPbrMap, uv)[int(channel + 0.5)];
}

#include "opaque-eligibility.glsl"
#include "impostor-planes.glsl"

void main() {
	OpaqueSurfaceSample surface = SampleEligibleOpaqueSurface();
	vec3 normal = normalize(inNormal);
	if (lighting.Material.x > 0.5) {
		vec3 mapped = texture(normalMap, surface.cellUv).xyz * 2.0 - 1.0;
		normal = normalize(CotangentFrame(normal, inWorldPosition, surface.cellUv) * mapped);
	}
	float roughness = lighting.Material.y > 0.5 ? texture(roughnessMap, surface.cellUv).r : 0.65;
	float occlusion = lighting.Material.z > 0.5 ? texture(occlusionMap, surface.cellUv).r : 1.0;
	float metalness = lighting.MaterialExtra.x > 0.5 ? texture(metalnessMap, surface.cellUv).r : 0.0;
	if (lighting.MaterialExtra.y > 0.5) {
		if (lighting.PackedPbrChannels.x < 4.0) roughness = PackedPbrValue(surface.cellUv, lighting.PackedPbrChannels.x);
		if (lighting.PackedPbrChannels.y < 4.0) occlusion = PackedPbrValue(surface.cellUv, lighting.PackedPbrChannels.y);
		if (lighting.PackedPbrChannels.w < 4.0) metalness = PackedPbrValue(surface.cellUv, lighting.PackedPbrChannels.w);
	}
	// `gbuffer.frag` says what each mode does with the material's alpha.
	vec3 colour = surface.colour.rgb * lighting.BaseColour.rgb;
	if (surface.alphaMode == 0u)
		colour = mix(vec3(1.0), colour * inSurfaceColour, surface.materialAlpha);
	else if (surface.alphaMode == 2u)
		colour *= mix(vec3(1.0), inSurfaceColour, surface.materialAlpha);
	else
		colour *= inSurfaceColour;
	WriteImpostor(
		colour * inColour.rgb,
		vec3(
			dot(lighting.MeshNormalX.xyz, normal),
			dot(lighting.MeshNormalY.xyz, normal),
			dot(lighting.MeshNormalZ.xyz, normal)
		),
		gl_FragCoord.z,
		vec4(roughness, metalness, occlusion, 1.0)
	);
}
