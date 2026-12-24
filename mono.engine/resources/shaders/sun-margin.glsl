#ifndef SUN_MARGIN_GLSL
#define SUN_MARGIN_GLSL
// How far off its surface a receiver asks one of the sun's maps, for all that read them.
//
// A map's taps land up to a texel to either side of the receiver, and so do the texels
// they find. Over that much a slanted surface rises by the slant, and would shade itself.
// The receiver moves off its surface along the normal by as much as clears that, counted
// in texels of the map. Moved so, and not towards the sun alone, it stays behind what
// stands on it: the shade of a thing begins at its foot.
//
// The maps are as deep as they are wide, `FitDirectionalLight`, so a texel is the same
// share of the depth as of the width.

// Texels along the normal of a surface edge on to the sun.
const float SUN_MARGIN_ALONG = 1.0;
// Texels up, for a wall. Its lowest taps would find the floor in front of it.
const float SUN_MARGIN_UP = 1.0;
// Texels towards the sun, always. The normals that a crown or a normal map bends are not
// those of the surface the map holds. A thing thinner than this along the light casts
// nothing on what it touches.
const float SUN_MARGIN_TOWARDS = 1.0;

// A normal of the world as the map sees it: xy across the map, z away from the sun.
vec3 SunFacing(mat4 light, vec3 normal) {
	return normalize(mat3(light) * normal * vec3(1.0, 1.0, 2.0));
}

// The same where only the sun's direction is at hand: the axes `FitDirectionalLight` lays
// a map along.
vec3 SunFacing(vec3 toLight, vec3 normal) {
	vec3 up = abs(toLight.y) > 0.99 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0);
	vec3 right = normalize(cross(up, toLight));
	return vec3(dot(right, normal), dot(cross(toLight, right), normal), -dot(toLight, normal));
}

// @param projected The receiver in the map's clip space.
// @param facing    Its normal by `SunFacing`. Which side it is of does not matter.
// @param up        The world's up by `SunFacing`.
// @param steep     How far from level the surface is: 0 for a floor, 1 for a wall.
// @param texel     One texel of the map in its own 0..1.
// @return Where to ask, in clip space, its depth ready to compare.
vec3 SunReceiver(vec3 projected, vec3 facing, vec3 up, float steep, float texel) {
	if (facing.z > 0.0) facing = -facing;
	vec3 away = facing * (SUN_MARGIN_ALONG * length(facing.xy)) + up * (SUN_MARGIN_UP * steep);
	return projected + (away * vec3(2.0, 2.0, 1.0) - vec3(0.0, 0.0, SUN_MARGIN_TOWARDS)) * texel;
}

vec3 SunReceiver(mat4 light, vec3 projected, vec3 normal, float texel) {
	return SunReceiver(projected, SunFacing(light, normal), SunFacing(light, vec3(0.0, 1.0, 0.0)), 1.0 - abs(normal.y), texel);
}

vec3 SunReceiver(vec3 toLight, vec3 projected, vec3 normal, float texel) {
	return SunReceiver(projected, SunFacing(toLight, normal), SunFacing(toLight, vec3(0.0, 1.0, 0.0)), 1.0 - abs(normal.y), texel);
}
#endif
