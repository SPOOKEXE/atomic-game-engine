// Light kept by place in the world (R08), so that a path may end at the next surface it
// meets with what earlier paths found there, and need not look for it again. The idea is
// that of a spatial hash of radiance (Binder et al., "Massively Parallel Path Space Filtering").
//
// A cell is a cube of space, one of six ways to face and what light, on average, falls on the
// surfaces in it, their own colour left out. Cells are found by a hash of all that, in a table
// that never grows. `ray-cache-fill.comp` sends the paths that add to it, `ray-cache-settle.comp`
// averages them with the frames before and lets go of cells nothing came by, and
// `path-common.glsl` looks them up.
//
// Define RAY_CACHE as the binding of the table in set 1, and RAY_CACHE_ACCESS as `readonly`
// or nothing.

// Cells, and how many places in a row a cell may be at. As `RAY_CACHE_BYTES` in RayCache.hpp has it.
const uint CACHE_CELLS = 262144u, CACHE_ROW = 8u;
// Where in the table begin, after each cell's key: a place in it that light was found at, its
// light and what is known of that, and what this frame's paths brought.
const uint CACHE_ANCHORS = CACHE_CELLS, CACHE_LIGHT = 2u * CACHE_CELLS, CACHE_SUMS = 6u * CACHE_CELLS;

layout(set = 1, binding = RAY_CACHE, std430) RAY_CACHE_ACCESS buffer RayCells { uint Data[]; } rayCells;

// Parts of one that sums are counted in, and the most one path may bring.
const float CACHE_PARTS = 1024.0, CACHE_BRIGHTEST = 256.0;
// An anchor is there, and something stands between it and other places of its cell.
const uint CACHE_ANCHORED = 1u << 30, CACHE_SPLIT = 1u << 31;

// What is known of a cell's light: the paths averaged, and frames since the last one came.
uint CacheKnown(uint paths, uint rested) {
	return min(paths, 0xffffu) | min(rested, 0xffffu) << 16;
}
uint CachePaths(uint known) {
	return known & 0xffffu;
}
uint CacheRested(uint known) {
	return known >> 16;
}
