// The order in which a reference picture's tiles of 8 by 8 pixels are visited. Tiles
// that follow each other lie far apart, so any few cost about as much a tile as the
// whole picture, and a frame can take as many as it has time for.
//
// Include with PATH_TILES the binding of the block, which `PathTiles` in
// ReferencePicture.hpp fills. Dispatches are PATH_TILES_ACROSS groups wide.
const uint PATH_TILES_ACROSS = 256u;

layout(set = 2, binding = PATH_TILES, std140) uniform PathTiles {
	uvec4 Grid;	 // tiles across, tiles in all, the step from one to the next
	uvec4 Run;	 // the first in the order, how many, how many of the order have a sample more
} pathTiles;

// The place in the order of this group's tile. Past the run there is nothing to do.
uint PathTileRank() {
	return pathTiles.Run.x + gl_WorkGroupID.y * PATH_TILES_ACROSS + gl_WorkGroupID.x;
}

bool PathTileMissing(uint rank) {
	return rank >= pathTiles.Run.x + pathTiles.Run.y;
}

uvec2 PathTileAt(uint rank) {
	uint tile = rank * pathTiles.Grid.z % pathTiles.Grid.y;
	return uvec2(tile % pathTiles.Grid.x, tile / pathTiles.Grid.x);
}
