// The vertex stage of every pass that draws smooth ground: a chunk's vertex,
// slid toward the level above by how far it is from the eye.
//
// The same function on the same numbers gives a vertex its place in the chunk
// that owns it and in the finer one that borrows it, so levels meet exactly
// while they slide.
layout(location = 0) in ivec4 inPlace;		// xyz in 1/256 cell, w: material | above << 8
layout(location = 1) in ivec4 inParent;		// xyz in the same steps, w: 1/512 metre from a river
layout(location = 2) in vec4 inNormals;		// octahedral: here, then the parent's
// The chunk's low corner from a whole voxel near the eye and the width of its cells, in voxels.
layout(location = 3) in vec4 inChunk;

// Which uniform block of its stage says where the ground lies. Water has blocks of its own
// before it.
#ifndef TERRAIN_BLOCK
#define TERRAIN_BLOCK 0
#endif

layout(set = 1, binding = TERRAIN_BLOCK) uniform Terrain {
	// Of places relative to the eye.
	mat4 ViewProjection;
	// x: a level's reach in its own cells. y: the share of it where sliding
	// starts. z: metres a voxel is wide. w: 1 to slide all the way, wherever a vertex is.
	vec4 Morph;
	// The share of that reach the vertices of each level have, four to a row. Under 1 where the
	// next finer chunks came late, and then the level looks like the one above it.
	vec4 Slides[6];
	// xyz: that whole voxel from the eye, so that the rows stay while the eye moves.
	vec4 Shift;
	// xyz where places are measured from, in the view's own metres.
	vec4 At;
	// `Round` of `terrain-weights.glsl`.
	vec4 Round;
} terrain;

// Of the materials: ground as it grew, and `render::TERRAIN_MOVED`.
const int TERRAIN_NATURAL = 255, TERRAIN_MOVED = 254;

vec3 TerrainNormal(vec2 packed) {
	vec3 normal = vec3(packed.x, 1.0 - abs(packed.x) - abs(packed.y), packed.y);
	if (normal.y < 0.0)
		normal.xz = (1.0 - abs(normal.zx)) * vec2(normal.x < 0.0 ? -1.0 : 1.0, normal.z < 0.0 ? -1.0 : 1.0);
	return normalize(normal);
}

struct TerrainVertex {
	// From the eye.
	vec3 Place;
	vec3 Normal;
	int Material;
	float Shore;
	// Metres its cells are wide. The same in every chunk that has the vertex.
	float Cell;
};

TerrainVertex LoadTerrainVertex() {
	float cell = inChunk.w * float(1 << (inPlace.w >> 8)) * terrain.Morph.z;
	// Exact up to the last product, so that both chunks at a border get the same place.
	precise vec3 corner = inChunk.xyz + terrain.Shift.xyz;
	vec3 here = (corner + vec3(inPlace.xyz) * (inChunk.w / 256.0)) * terrain.Morph.z;
	vec3 parent = (corner + vec3(inParent.xyz) * (inChunk.w / 256.0)) * terrain.Morph.z;
	vec3 away = abs(here);
	int level = findMSB(int(inChunk.w)) + (inPlace.w >> 8);
	float reach = terrain.Morph.x * cell * terrain.Slides[level >> 2][level & 3];
	float slide = clamp(
		(max(away.x, max(away.y, away.z)) - reach * terrain.Morph.y) / (reach * (1.0 - terrain.Morph.y)), 0.0, 1.0
	);
	slide = max(slide, terrain.Morph.w);
	TerrainVertex vertex;
	vertex.Place = mix(here, parent, slide);
	vertex.Normal = normalize(mix(TerrainNormal(inNormals.xy), TerrainNormal(inNormals.zw), slide));
	vertex.Material = inPlace.w & 255;
	vertex.Shore = float(inParent.w) / 512.0;
	vertex.Cell = cell * (1.0 + slide);
	return vertex;
}
