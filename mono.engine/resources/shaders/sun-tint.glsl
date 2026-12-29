// The colour of the sun's light behind clear things, from the map `sun-tint.frag` draws beside
// the shadow map around the eye.

#include "sun-cascade-coverage.glsl"

// What clear things leave of the sun's light at a place. All of it where the map does not reach.
//
// @param projected The place in the clip space of the shadow map around the eye.
// @param fades     Whether light goes on past the map, where the wide ones have no colour.
vec3 SunTint(sampler2D tintImage, vec3 projected, bool fades) {
	if (any(greaterThan(abs(projected.xy), vec2(1.0)))) return vec3(1.0);
	float held = fades ? SunNearCoverage(projected) : 1.0;
	if (held <= 0.0) return vec3(1.0);
	vec2 uv = vec2(projected.x * 0.5 + 0.5, 0.5 - projected.y * 0.5);
	vec4 nearest = textureGather(tintImage, uv, 3);
	// Before the first of them, seen from the sun, there is nothing to colour the light.
	if (projected.z <= min(min(nearest.x, nearest.y), min(nearest.z, nearest.w))) return vec3(1.0);
	return exp(-held * max(textureLod(tintImage, uv, 0.0).rgb, vec3(0.0)));
}
