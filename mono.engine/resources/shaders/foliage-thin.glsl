// The last stretch of the sun's maps, where the shade of plants thins out.
//
// A map holds the plants up to some way off and follows the eye in steps. Were a plant's
// shade whole up to there, it would come at once with a step. Here it comes a texel at a
// time: by a pattern in cells of a metre that lies still in the world as the sun sees it,
// and is another one for each plant.

// Where a point is as the sun sees it, in metres. `light` is the map's matrix.
vec2 SunAcross(mat4 light, vec3 world) {
	vec3 right = vec3(light[0].x, light[1].x, light[2].x), up = vec3(light[0].y, light[1].y, light[2].y);
	return vec2(dot(right, world) / length(right), dot(up, world) / length(up));
}

// Whether the shade of a plant is gone at `across`.
//
// @param fade As `foliage-cull.comp` files it.
// @param root Any point that is the plant's own.
bool FoliageThinned(uint fade, vec2 across, vec3 root) {
	// `FOLIAGE_THINNED`.
	if ((fade & 128u) == 0u) return false;
	float own = dot(root, vec3(0.7549, 0.4377, 0.5698));
	float noise = fract(52.9829189 * fract(dot(floor(across), vec2(0.06711056, 0.00583715))) + own);
	return noise * 63.0 < float(fade & 63u);
}
