// What the passes that list a group's points for one eye share. `GroupCullUniforms` in
// InstanceGroups.hpp.
//
// A list is one of the group's meshes and one of its levels of detail.
#include "group-common.glsl"

const uint GROUP_LISTS = GROUP_MESHES * GROUP_LEVELS;

struct CullKind {
	// The mesh's own middle and half size, and what the size of its box counts for: more
	// than one where a shader moves the vertices.
	vec4 CentreReach;
	// w: past how many metres from the eye it is hidden, or nought.
	vec4 ExtentHide;
	// Least distance of the levels past the first, and the pixels a triangle should cover.
	vec4 DistancesTarget;
	// Of each level, or nought for none.
	uvec4 Triangles;
};
layout(set = 2, binding = 0, std140) uniform GroupCullUniforms {
	vec4 Planes[6];
	// w: what a distance is multiplied by.
	vec4 Eye;
	// x: pixels a metre covers, at one metre or, with y set, at every distance. z: pixels a
	// point must span there. w: what `Inside` scales by, or nought for none.
	vec4 Sight;
	// Points, meshes, how many of the planes count and the pass.
	uvec4 Counts;
	// Draws, the first of this eye's, and the first of the group's in the table.
	uvec4 Draws;
	// The group's first count, the first of its points in the lists, its first row, and a bit for
	// each mesh that is listed at any size.
	uvec4 Lists;
	// The light of a finer map, which has what stands well inside it.
	mat4 Inside;
	CullKind Kinds[GROUP_MESHES];
} draw;
