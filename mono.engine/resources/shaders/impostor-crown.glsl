// How a plant's impostor shades itself. Comes after `impostor-look.glsl`.
#include "crown-shade.glsl"

// @param scale, shift Take a squeezed point into the crown's ball. The second's last is how
//                     fast light fades there, or nought for a plant that shades nothing.
// @return The share of the sun and of the sky the plant leaves for the point.
vec2 ImpostorCrown(ImpostorHit hit, vec3 scale, vec4 shift, vec3 shrink, vec3 toSun) {
	if (shift.w <= 0.0) return vec2(1.0);
	return mix(vec2(1.0), CrownLight(hit.Point * scale + shift.xyz, shrink, toSun, shift.w), hit.Traits.w);
}

// Many leaves share a pixel far off, and only their mean normal is left. The share of the
// sun they catch between them over what one leaf that faces the mean way would. Their normals
// are taken to stand in a ring round the mean, which is how short of one it is.
//
// @param facing   The mean normal's cosine to the sun.
// @param together The length of the mean, 0 to 1.
// @param through  How much light passes through a leaf.
float SpreadSun(float facing, float together, float through) {
	if (facing <= 0.0) return 1.0;
	float middle = together * facing;
	float swing = sqrt(max((1.0 - together * together) * (1.0 - facing * facing), 0.0));
	float caught = middle;
	if (swing > middle)
		caught = (middle * acos(-middle / swing) + sqrt(swing * swing - middle * middle)) / 3.14159265;
	// Those turned away show the sun through them, as `SurfaceTransmission` has it.
	return min((caught + 0.65 * through * (caught - middle)) / facing, 1.0);
}

// Leaves that face apart shine over a wider angle than each of them does.
float SpreadRoughness(float rough, float together) {
	return pow(min(pow(rough, 4.0) + 2.0 * (1.0 - together), 1.0), 0.25);
}
