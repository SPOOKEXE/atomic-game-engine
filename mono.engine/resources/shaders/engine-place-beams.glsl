// `engine-place.glsl` and `engine-air.glsl` for a fragment shader of the scene's passes that does not
// read the portals' beams: their block has the rows too.
#ifndef ENGINE_PLACE_BEAMS_GLSL
#define ENGINE_PLACE_BEAMS_GLSL

layout(set = 3, binding = 2) uniform Beams {
	vec4 Table[48];
	vec4 Head[12];
} beams;
#define AIR_HEAD(row) beams.Head[row]
#define AIR_TABLE(row) beams.Table[row]
#include "engine-place.glsl"
#include "engine-air.glsl"

#endif
