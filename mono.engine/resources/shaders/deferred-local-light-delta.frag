#version 450
#extension GL_GOOGLE_include_directive : require
#include "deferred-lighting.glsl"

layout(location = 0) out vec4 outDelta;

bool LocalShadowFace(vec3 fromLight) {
	if (pass.Shadow.z < 0.0) return true;
	int face = int(pass.Shadow.z + 0.5);
	vec3 axis = abs(fromLight);
	if (axis.x >= axis.y && axis.x >= axis.z) return face == (fromLight.x >= 0.0 ? 0 : 1);
	if (axis.y >= axis.z) return face == (fromLight.y >= 0.0 ? 2 : 3);
	return face == (fromLight.z >= 0.0 ? 4 : 5);
}

void main() {
	vec2 geometryUv = inUv * pass.Target.zw;
	vec4 albedo = texture(albedoImage, geometryUv);
	vec4 packed = texture(normalImage, geometryUv);
	float depth = texture(depthImage, inUv).r;
	if (depth >= pass.Planes.y || packed.a < 0.5) { outDelta = vec4(0.0); return; }
	vec3 normal = normalize(packed.xyz * 2.0 - 1.0);
	vec4 material = texture(materialImage, geometryUv);
	vec3 world = WorldAt(inUv, depth);
	vec3 offset = lights.Position[0].xyz - world;
	float distanceToLight = length(offset);
	float range = lights.Position[0].w;
	if (range <= 0.0 || distanceToLight > range || !LocalShadowFace(world - lights.Position[0].xyz)) {
		outDelta = vec4(0.0); return;
	}
	vec3 direction = offset / max(distanceToLight, 1e-4);
	SurfaceScatter scatter = ScatterAt(geometryUv, packed, world);
	LampLight lamp = LampOnto(0, world, normalize(pass.Eye.xyz - world), normal, albedo.rgb, packed, material, scatter);
	float visibility = LocalShadowMapVisibility(
		shadowImage, pass.LightViewProjection, pass.Shadow, ScatterLeaves(scatter.Bleed, world, normal, direction), normal, direction
	);
	// What `LocalLight` has added of this lamp already, less of it where fog lies before it.
	float shone = lights.Colour[0].w < 0.0 ? 0.0 : 1.0;
	float clear = 1.0 - FogShare(pass.Fog.xy, distance(world, pass.Eye.xyz));
	outDelta = vec4((lamp.Matte * (visibility - 1.0) + lamp.Shine * (visibility - shone)) * clear, 0.0);
}
