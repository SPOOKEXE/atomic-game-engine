// SkinContact's SelfContact hash grid: a counting sort of posed triangles by
// the cell of their centroid. Words: counts, then starts (one more), then
// cursors, then the sorted triangle ids. Counting and placing use atomics, but
// a query keeps the nearest triangle with ties to the lowest id, so its
// answer does not depend on the order a cell was filled in.

#ifndef DEFORM_SELF_GRID_GLSL
#define DEFORM_SELF_GRID_GLSL

#define SELF_GRID_CELLS 65536u
#define SELF_GRID_COUNTS 0u
#define SELF_GRID_STARTS SELF_GRID_CELLS
#define SELF_GRID_CURSORS (2u * SELF_GRID_CELLS + 1u)
#define SELF_GRID_ENTRIES (3u * SELF_GRID_CELLS + 1u)

ivec3 SelfGridCell(vec3 point, float cell) {
	return ivec3(floor(point / cell));
}

uint SelfGridHash(ivec3 cell) {
	uint h = uint(cell.x) * 73856093u ^ uint(cell.y) * 19349663u ^ uint(cell.z) * 83492791u;
	return h & (SELF_GRID_CELLS - 1u);
}

#endif
