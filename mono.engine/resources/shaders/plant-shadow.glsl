// Which of two shadows of the plants a pixel takes: near by the sun's maps, which show
// every leaf, and past `reach` the boxes of haze rays meet, as the maps' texels are
// coarser than a plant there. One blends into the other.
//
// The maps end at a distance and not at a depth: towards the sides of a wide picture a
// surface at half the depth is as far away.
//
// @param aside From the line through the middle of the lens to the surface, at its depth.
// @param maps  How far around which depth the maps have them: the eye's own, or what a
//              camera with parallel rays looks at.
float PlantsMapped(vec3 aside, float depth, vec2 maps) {
	float away = length(vec2(length(aside), depth - maps.y));
	return maps.x > 0.0 ? 1.0 - smoothstep(0.8 * maps.x, maps.x, away) : 0.0;
}
