// Which of two shadows of the plants a pixel takes: near by the sun's maps, which show
// every leaf, and past `reach` the boxes of haze rays meet, as the maps' texels are
// coarser than a plant there. One blends into the other.
float PlantsMapped(float depth, float reach) {
	return reach > 0.0 ? 1.0 - smoothstep(0.8 * reach, reach, depth) : 0.0;
}
