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

// The way up: near the eye the one there will do. A pass that includes `engine-place.glsl` before
// this has it on a round body too.
vec3 SunMarginLevel() {
#ifdef ENGINE_PLACE_GLSL
	if (PLACE_BODY.w > 0.0) return PLACE_BODY.xyz;
#endif
	return vec3(0.0, 1.0, 0.0);
}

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
	return SunReceiver(projected, SunFacing(light, normal), SunFacing(light, SunMarginLevel()), 1.0 - abs(dot(normal, SunMarginLevel())), texel);
}

vec3 SunReceiver(vec3 toLight, vec3 projected, vec3 normal, float texel) {
	return SunReceiver(projected, SunFacing(toLight, normal), SunFacing(toLight, SunMarginLevel()), 1.0 - abs(dot(normal, SunMarginLevel())), texel);
}

// How much of the sun one of its maps lets through to a receiver.
//
// Each of the four texels around it is compared by itself and the answers are blended.
// Depths are not: where rays shade the ground the map holds plants alone, and a leaf
// blended with the empty texel beside it lies far behind the ground.
//
// @param region xy the map's scale in the image, zw its offset.
// @param at     What `SunReceiver` gave.
// @param facing The receiver's normal by `SunFacing`, of either side.
// @param texel  One texel of the map in its own 0..1.
// @param aside  How many texels from `at` to look, for a wider read made of several.
float SunTexelsLit(sampler2D map, vec4 region, vec3 at, vec3 facing, float texel, vec2 aside) {
	// Counted in texels of this map, from the middle of its first one.
	vec2 own = vec2(at.x * 0.5 + 0.5, 0.5 - at.y * 0.5) / texel - 0.5 + aside;
	vec2 share = fract(own);
	// The corner the four meet at, where rounding cannot pick others. They stay inside
	// the map's own block.
	vec2 corner = clamp(floor(own) + 1.0, vec2(1.0), vec2(1.0 / texel - 1.0));
	// Where the receiver's own plane lies nearer to the sun at one of them than here, it
	// is compared there, so that a slope does not shade itself. Where it lies deeper it is
	// not: below the foot of a wall there is the floor, and no wall. What the way off the
	// surface has cleared already is not cleared twice, or the plane of a wall would reach
	// through the roof it carries.
	vec2 slope = vec2(-facing.x, facing.y) / (abs(facing.z) < 0.01 ? 0.01 : facing.z) * texel;
	vec2 back = aside - share;
	float cleared = (SUN_MARGIN_ALONG * length(facing.xy) / max(abs(facing.z), 0.01) + 0.5 * SUN_MARGIN_TOWARDS) * texel;
	vec4 receiver = at.z + min(slope.x * (vec4(0.0, 1.0, 1.0, 0.0) + back.x) +
		slope.y * (vec4(1.0, 1.0, 0.0, 0.0) + back.y) + cleared, 0.0);
	vec4 lit = step(receiver, textureGather(map, corner * texel * region.xy + region.zw));
	vec2 across = mix(lit.wx, lit.zy, share.x);
	return mix(across.x, across.y, share.y);
}

// The same from four reads side by side. From one read alone an edge that runs askew over the
// map shows every texel of it as a stair.
//
// @param apart Texels from one read to the next. The answer is a blend of this many and two more
//              each way, and beyond two the reads leave some out.
float SunTexelsBlended(sampler2D map, vec4 region, vec3 at, vec3 facing, float texel, float apart) {
	float lit = 0.0;
	for (int index = 0; index < 4; index++) {
		vec2 aside = vec2((index & 1) == 0 ? -0.5 : 0.5, (index & 2) == 0 ? -0.5 : 0.5) * apart;
		lit += SunTexelsLit(map, region, at, facing, texel, aside);
	}
	return lit * 0.25;
}

float SunTexelsBlended(sampler2D map, vec4 region, vec3 at, vec3 facing, float texel) {
	return SunTexelsBlended(map, region, at, facing, texel, 1.0);
}
#endif
