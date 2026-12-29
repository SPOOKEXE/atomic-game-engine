// The sun's own map and those of local lights. Shared by shading and retained radiance
// correction.

#include "sun-margin.glsl"

// Four taps around `at`, which is where to ask in clip space with its depth ready to compare.
float ShadowTaps(sampler2D shadowImage, vec3 at, float texel) {
	vec2 uv = vec2(at.x * 0.5 + 0.5, 0.5 - at.y * 0.5);
	float lit = 0.0;
	for (int index = 0; index < 4; index++) {
		vec2 offset = vec2((index & 1) == 0 ? -0.5 : 0.5, (index & 2) == 0 ? -0.5 : 0.5) * texel;
		lit += at.z <= texture(shadowImage, uv + offset).r ? 0.25 : 0.0;
	}
	return lit;
}

bool OutsideShadowMap(vec3 projected) {
	return any(greaterThan(abs(projected.xy), vec2(1.0))) || projected.z > 1.0;
}

// How much of the sun reaches a place by the map around the eye, 1 outside it.
//
// @param shadow x: whether there is a map. y: one texel of it in its own 0..1.
// @param normal The receiver's, of either side.
float DirectionalShadowVisibility(sampler2D shadowImage, mat4 lightViewProjection, vec4 shadow, vec3 world, vec3 normal) {
	if (shadow.x < 0.5) return 1.0;
	vec3 projected = (lightViewProjection * vec4(world, 1.0)).xyz;
	if (OutsideShadowMap(projected)) return 1.0;
	return SunTexelsLit(shadowImage, vec4(1.0, 1.0, 0.0, 0.0), SunReceiver(lightViewProjection, projected, normal, shadow.y),
		SunFacing(lightViewProjection, normal), shadow.y, vec2(0.0));
}

// How many metres of whatever the map holds a place lies under, seen from the sun, and none
// outside the map. A place on the sunny side of its own body lies under next to nothing.
//
// @param perMetre How much of the map's depth a metre toward the sun is.
float SunBuried(sampler2D shadowImage, vec3 projected, float perMetre, float texel) {
	if (OutsideShadowMap(projected)) return 0.0;
	vec2 uv = vec2(projected.x * 0.5 + 0.5, 0.5 - projected.y * 0.5);
	float under = 0.0;
	// Further apart than the shadow's own taps: light in a body has no sharp edge.
	for (int index = 0; index < 4; index++) {
		vec2 offset = vec2((index & 1) == 0 ? -1.0 : 1.0, (index & 2) == 0 ? -1.0 : 1.0) * texel;
		under += 0.25 * max(projected.z - texture(shadowImage, uv + offset).r, 0.0);
	}
	return under / max(perMetre, 1e-9);
}

// The same for one face of a local light, whose map widens with the distance.
float LocalShadowMapVisibility(sampler2D shadowImage, mat4 lightViewProjection, vec4 shadow, vec3 world, vec3 normal, vec3 toLight) {
	if (shadow.x < 0.5) return 1.0;
	vec4 lightPosition = lightViewProjection * vec4(world, 1.0);
	vec3 projected = lightPosition.xyz / max(lightPosition.w, 1e-6);
	if (OutsideShadowMap(projected)) return 1.0;
	float bias = 0.0015 + 0.0045 * (1.0 - max(dot(normal, toLight), 0.0));
	return ShadowTaps(shadowImage, projected - vec3(0.0, 0.0, bias), shadow.y);
}
