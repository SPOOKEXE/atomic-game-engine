// The planes that pictures and patterns of the ground lie on round a body.
//
// Flat ground has one plane, x and z. A ball has none that is level everywhere, so its faces, as
// those of a cube, are cut into tiles of equal angles, and each has a plane of its own that is level
// in its middle. No place is more than three degrees off its plane, so nothing is stretched. A plane
// belongs to the body, so nothing slides when the eye or the world's origin moves. Where two
// tiles meet they fade into each other.
//
// `TerrainTiles.hpp` is the same in doubles, and gives the offsets of the tiles round the eye.
// Farther off a pixel is wide enough for what floats leave out. A test reads it as C++.
#ifndef TERRAIN_TILES_GLSL
#define TERRAIN_TILES_GLSL

const int TILE_SIDE = 16;		// tiles a face is long
// The share of a tile next to its border over which it fades. There the ground is read twice, so it is no
// wider than it takes to hide the border.
const float TILE_FADE = 0.05f;
const float TILE_ANGLE = 1.2732395447351628f; // four over pi

struct TerrainTile {
	// The plane and its way up, of length one.
	vec3 Right, Up, On;
	int Index;
};

// The two tiles that a place shows most, and how much of the second.
struct TerrainTiles {
	TerrainTile First, Second;
	float Share;
};

// Which face a way goes through: its axis, and the sign it has along it.
ivec2 TileFace(vec3 way) {
	vec3 far = abs(way);
	int axis = far.x >= far.y && far.x >= far.z ? 0 : far.y >= far.z ? 1 : 2;
	return ivec2(axis, way[axis] < 0.0f ? -1 : 1);
}

// Where on that face, in tiles.
vec2 TilePlace(vec3 way, ivec2 face) {
	float along = abs(way[face.x]);
	vec2 at = vec2(way[(face.x + 1) % 3], way[(face.x + 2) % 3]) / along;
	return (vec2(atan(at.x), atan(at.y)) * TILE_ANGLE * 0.5f + 0.5f) * float(TILE_SIDE);
}

// The way to a place of a face. Past the edge of the face it goes on over the next one.
vec3 TileWay(ivec2 face, vec2 place) {
	vec2 at = (place / float(TILE_SIDE) * 2.0f - 1.0f) / TILE_ANGLE;
	vec3 way = vec3(0.0f);
	way[face.x] = float(face.y);
	way[(face.x + 1) % 3] = tan(at.x);
	way[(face.x + 2) % 3] = tan(at.y);
	return normalize(way);
}

// The tile a way goes through.
TerrainTile TileOf(vec3 way) {
	ivec2 face = TileFace(way);
	ivec2 cell = clamp(ivec2(floor(TilePlace(way, face))), ivec2(0), ivec2(TILE_SIDE - 1));
	TerrainTile tile;
	tile.Up = TileWay(face, vec2(cell) + 0.5f);
	int first = (face.x + 1) % 3;
	vec3 right = tile.Up * -tile.Up[first];
	right[first] += 1.0f;
	tile.Right = normalize(right);
	tile.On = cross(tile.Right, tile.Up);
	tile.Index = ((face.x * 2 + (face.y < 0 ? 1 : 0)) * TILE_SIDE + cell.y) * TILE_SIDE + cell.x;
	return tile;
}

TerrainTiles TilesAt(vec3 way) {
	TerrainTiles tiles;
	tiles.First = TileOf(way);
	tiles.Second = tiles.First;
	tiles.Share = 0.0f;
	ivec2 face = TileFace(way);
	vec2 place = TilePlace(way, face), part = place - floor(place);
	vec2 next = 0.5f - 0.5f * smoothstep(vec2(0.0f), vec2(TILE_FADE), min(part, 1.0f - part));
	// Four may meet, and the two that show least are taken off the others, so that none comes in with
	// a step.
	float beside = next.x * (1.0f - next.y), over = next.y * (1.0f - next.x), least = min(beside, over);
	float own = (1.0f - next.x) * (1.0f - next.y) - least, other = max(beside, over) - least;
	if (other <= 0.0f) return tiles;
	vec2 toward = beside >= over ? vec2(part.x < 0.5f ? -1.0f : 1.0f, 0.0f) : vec2(0.0f, part.y < 0.5f ? -1.0f : 1.0f);
	tiles.Second = TileOf(TileWay(face, floor(place) + 0.5f + toward));
	tiles.Share = other / max(own + other, 1e-6f);
	return tiles;
}

// A way or a place in the axes of a tile, and back.
vec3 TileTo(TerrainTile tile, vec3 way) {
	return vec3(dot(way, tile.Right), dot(way, tile.Up), dot(way, tile.On));
}
vec3 TileFrom(TerrainTile tile, vec3 way) {
	return tile.Right * way.x + tile.Up * way.y + tile.On * way.z;
}

#endif
