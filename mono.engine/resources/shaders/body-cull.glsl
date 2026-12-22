// What the passes that list bodies to draw share. `BodyDrawUniforms` in
// `BodyDraw.hpp`.
//
// A list is a set, a shape and a level of detail. Set zero holds every body, for
// shadows, mirrors and other eyes, and set one what the camera sees.

const uint BODY_SETS = 2u;
const uint BODY_LEVELS = 2u;
const uint BODY_LISTS = BODY_SETS * 8u * BODY_LEVELS;

layout(set = 2, binding = 0, std140) uniform BodyDrawUniforms {
	vec4 Planes[6];
	// Eye, and how many times its own radius away a body loses detail.
	vec4 Eye;
	// Slots, pass.
	uvec4 Counts;
	// Radius at full size, for each shape.
	vec4 Radii[2];
	// Index count, first index, vertex offset, for each shape and level.
	uvec4 Meshes[16];
} draw;
