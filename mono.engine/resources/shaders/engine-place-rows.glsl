// The rows of `engine-place.glsl` and `engine-air.glsl` in a block of their own, for a pass that does
// not bind the sun's wide maps. `PlaceRows` in `AirModel.hpp` is the same.
//
// The caller defines PLACE_SET and PLACE_BINDING.
#ifndef ENGINE_PLACE_ROWS_GLSL
#define ENGINE_PLACE_ROWS_GLSL

layout(set = PLACE_SET, binding = PLACE_BINDING) uniform Place {
	vec4 Head[12];
	vec4 Table[48];
} place;

#define AIR_HEAD(row) place.Head[row]
#define AIR_TABLE(row) place.Table[row]

#include "engine-place.glsl"

#endif
