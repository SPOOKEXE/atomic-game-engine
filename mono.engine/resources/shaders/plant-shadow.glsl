// Which of two shadows of the plants a pixel takes: near by the sun's maps, which show
// every leaf, and past `reach` the boxes of haze rays meet, as the maps' texels are
// coarser than a plant there. One blends into the other.
//
// @param maps How far around which depth the maps have them: the eye's own, or what a
//             camera with parallel rays looks at.
float PlantsMapped(float depth, vec2 maps) {
	return maps.x > 0.0 ? 1.0 - smoothstep(0.8 * maps.x, maps.x, abs(depth - maps.y)) : 0.0;
}
