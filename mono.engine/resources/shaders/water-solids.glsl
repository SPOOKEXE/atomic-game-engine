// Where a view's picture holds anything solid, coarsely, for rays that would march over it in vain.
//
// The picture is cut into tiles, and each knows how many of the tiles above it and to its left,
// itself among them, hold something. Four of those counts say whether a whole rectangle of the
// picture is open sky. `water-solids.comp` writes them.

#ifndef WATER_SOLIDS_GLSL
#define WATER_SOLIDS_GLSL

// `SOLID_TILES` of `WaterSolids.cpp`.
const uvec2 SOLID_TILES = uvec2(64, 36);
const uint SOLID_ROW = SOLID_TILES.x + 1u;
const uint SOLID_COUNTS = SOLID_ROW * (SOLID_TILES.y + 1u);

#endif
