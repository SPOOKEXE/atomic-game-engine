// How much of the sky's light the crowns of a view let down to a point.
//
// `FoliageDevice::RecordCrowns` draws every plant that has a `CrownShade` into a map from
// above: in x the share of light its crown stops straight down, in w the share it stops on
// a slant, and in y and z the middle height and the half height of the crowns there, times
// w. The crowns hang above a point, so a ring of the sky is the average over a circle that
// is wider the lower the ring and the higher the crowns, and a level of the map holds that.
//
// Before this, define CROWN_IMAGE and CROWN_FRAME, the map and its `CrownFrame`. A shader whose
// samplers are all taken defines CROWN_ROWS_BINDING instead, and reads the copy of the map
// that `crown-rows.comp` made.

#ifndef CROWN_SKY_GLSL
#define CROWN_SKY_GLSL
#include "crown-frame.glsl"

#ifdef CROWN_ROWS_BINDING
layout(std430, set = 2, binding = CROWN_ROWS_BINDING) readonly buffer CrownRows {
	CrownFrame Frame;
	// x: texels a side of the first level here. y: how many texels of the map one of them is
	// across. z: how many levels there are, one after the other.
	uvec4 Shape;
	vec4 Texels[];
} crownRows;
#define CROWN_FRAME crownRows.Frame

vec4 CrownLevel(vec2 at, uint level) {
	uint side = max(crownRows.Shape.x >> level, 1u);
	// The levels before this one, each a quarter of the last.
	uint first = (crownRows.Shape.x * crownRows.Shape.x - side * side) / 3u * 4u;
	vec2 place = clamp(at * float(side) - 0.5, vec2(0.0), vec2(float(side - 1u)));
	uvec2 low = uvec2(place), high = min(low + 1u, uvec2(side - 1u));
	vec2 share = place - vec2(low);
	return mix(
		mix(crownRows.Texels[first + low.y * side + low.x], crownRows.Texels[first + low.y * side + high.x], share.x),
		mix(crownRows.Texels[first + high.y * side + low.x], crownRows.Texels[first + high.y * side + high.x], share.x),
		share.y
	);
}

// @param across How wide the area to average is, as a share of the map.
vec4 CrownsOver(vec2 at, float across) {
	float level = clamp(log2(max(across * float(crownRows.Shape.x), 1.0)), 0.0, float(crownRows.Shape.z - 1u));
	uint low = uint(level);
	return mix(CrownLevel(at, low), CrownLevel(at, min(low + 1u, crownRows.Shape.z - 1u)), level - float(low));
}
#else
vec4 CrownsOver(vec2 at, float across) {
	return textureLod(CROWN_IMAGE, at, log2(max(across * float(textureSize(CROWN_IMAGE, 0).x), 1.0)));
}
#endif

// @param metres How far from the point the ring passes the crowns.
// @param slant  0 for the share straight down, 1 for the one on a slant.
float CrownStops(vec2 at, float metres, float slant, float height) {
	vec4 found = CrownsOver(at, metres * CROWN_FRAME.Window.z);
	if (found.w < 1e-5) return 0.0;
	float middle = found.y / found.w, tall = max(found.z / found.w, 0.1);
	return mix(found.x, found.w, slant) * clamp((middle + tall - height) / (2.0 * tall), 0.0, 1.0);
}

// @return 1 where no crown is near, and under a wood close to nought.
float CrownSky(vec3 world) {
	vec4 window = CROWN_FRAME.Window;
	if (window.z <= 0.0) return 1.0;
	vec3 place = CrownPlace(CROWN_FRAME, world);
	vec2 at = (place.xz - window.xy) * window.z;
	vec2 edge = min(at, 1.0 - at);
	float inside = clamp(min(edge.x, edge.y) * 16.0, 0.0, 1.0);
	if (inside <= 0.0) return 1.0;
	// An eighth of the map round the point says whether there is a crown at all, and how high
	// they hang.
	vec4 around = CrownsOver(at, 0.125);
	if (around.w < 1e-5) return 1.0;
	float height = place.y - window.w;
	float above = max(around.y / around.w - height, 0.5 * around.z / around.w);
	// Rings between 0, 30, 50, 70 and 90 degrees from straight up, each by its share of the
	// light on level ground.
	float stops = 0.25 * CrownStops(at, 1.15 * above, 0.0, height);
	stops += 0.34 * CrownStops(at, 2.4 * above, 0.5, height);
	stops += 0.29 * CrownStops(at, 5.5 * above, 1.0, height);
	stops += 0.12 * CrownStops(at, 12.0 * above, 1.0, height);
	return 1.0 - stops * inside;
}

// The same for a leaf, whose `openness` already holds the shade of its own crown: the
// darker of the two counts and not both.
float CrownSkyOnLeaf(vec3 world, float openness) {
	return min(CrownSky(world) / max(openness, 1e-3), 1.0);
}
#endif
