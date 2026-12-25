// How a plant's impostor shades itself. Comes after `impostor-look.glsl`.
#include "crown-shade.glsl"

// @param scale, shift Take a squeezed point into the crown's ball. The second's last is how
//                     fast light fades there, or nought for a plant that shades nothing.
// @return The share of the sun and of the sky the plant leaves for the point.
vec2 ImpostorCrown(ImpostorHit hit, vec3 scale, vec4 shift, vec3 shrink, vec3 toSun) {
	if (shift.w <= 0.0) return vec2(1.0);
	return mix(vec2(1.0), CrownLight(hit.Point * scale + shift.xyz, shrink, toSun, shift.w), hit.Traits.w);
}
