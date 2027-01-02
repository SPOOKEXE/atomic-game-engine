// The sun's own map and those of local lights. Shared by shading and retained radiance
// correction.

#include "sun-margin.glsl"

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
	return SunTexelsBlended(shadowImage, vec4(1.0, 1.0, 0.0, 0.0),
		SunReceiver(lightViewProjection, projected, normal, shadow.y), SunFacing(lightViewProjection, normal), shadow.y);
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

// Texels of a lamp's map along the normal of a surface edge on to the lamp, and towards the lamp.
const float LAMP_MARGIN_ALONG = 1.5;
const float LAMP_MARGIN_TOWARDS = 1.0;
// The least such a texel counts as, as a share of how far off the world's origin is: 15 mm at 5 km.
const float LAMP_MARGIN_ROUNDING = 3e-6;

// The same for one face of a local light, whose map widens with the distance.
//
// The receiver moves off its surface as `SunReceiver` has it, in texels as wide as they are there.
// They are millimetres, so the way along the normal alone clears a slope.
//
// @param normal The receiver's, of either side.
float LocalShadowMapVisibility(sampler2D shadowImage, mat4 lightViewProjection, vec4 shadow, vec3 world, vec3 normal, vec3 toLight) {
	if (shadow.x < 0.5) return 1.0;
	float away = (lightViewProjection * vec4(world, 1.0)).w;
	vec3 across = vec3(lightViewProjection[0].x, lightViewProjection[1].x, lightViewProjection[2].x);
	float texel = 2.0 * shadow.y * max(away, 0.0) / length(across);
	// Kilometres from the world's origin places are rounded by more than that.
	texel = max(texel, length(world) * LAMP_MARGIN_ROUNDING);
	float facing = dot(normal, toLight);
	vec3 off = normal * (sign(facing) * LAMP_MARGIN_ALONG * sqrt(max(1.0 - facing * facing, 0.0)));
	vec4 lightPosition = lightViewProjection * vec4(world + (off + toLight * LAMP_MARGIN_TOWARDS) * texel, 1.0);
	vec3 projected = lightPosition.xyz / max(lightPosition.w, 1e-6);
	if (projected.z > 1.0) return 1.0;
	// Four texels, each compared by itself. The way off the surface may lead over the edge to the
	// next face, whose map is not at hand, and the last texel of this one is right beside it.
	vec2 own = clamp(
		vec2(projected.x * 0.5 + 0.5, 0.5 - projected.y * 0.5) / shadow.y - 0.5, vec2(0.0), vec2(1.0 / shadow.y - 1.001)
	);
	vec2 share = fract(own);
	vec4 lit = step(vec4(projected.z), textureGather(shadowImage, (floor(own) + 1.0) * shadow.y));
	vec2 aside = mix(lit.wx, lit.zy, share.x);
	return mix(aside.x, aside.y, share.y);
}
