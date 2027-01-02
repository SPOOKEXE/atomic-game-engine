// What the waves of a shore left behind, as `water-shore-memory.comp` keeps it.
//
// Two images over the box of the shore, by the place where the water rests. The first has
// foam from 0 to 1 in r, metres of water still on ground a wave has left in g, how wet that
// ground is from 0 to 1 in b, and the highest water there lately in a, in metres over the
// still water. The second has the metres its foam has drifted.

#ifndef WATER_SHORE_MEMORY_GLSL
#define WATER_SHORE_MEMORY_GLSL

// The `a` of a place no wave has reached: under all that any reaches, and near enough to
// it that the edge between two texels is no step.
const float NEVER_WET = -8.0;

// Where in the images `rest` is, on the shore of a body.
vec2 WaterShorePlace(WaterShoreRow shore, vec2 rest) {
	return (rest - shore.Box.xy) / (shore.Maps.xy * shore.Box.z);
}

#endif
