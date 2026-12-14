// The cell hash. Four levels of cell, each half the edge of the last, so a
// field of gravel and boulders does not search boulder-sized cells of gravel. A
// body sits in the smallest level whose edge is at least its own width.

const uint CELL_LEVELS = 4u;

struct SortedBody {
	// w the bounding radius.
	vec4 Position;
	// Slot, active index or `BODY_NONE`, level, reach past the surface.
	uvec4 Info;
};

float CellEdge(uint level) {
	return body.Tuning.w / float(1u << level);
}

uint CellLevelOf(float radius) {
	uint level = 0u;
	while (level + 1u < CELL_LEVELS && CellEdge(level + 1u) >= 2.0 * radius)
		level++;
	return level;
}

ivec3 CellOf(vec3 position, uint level) {
	return ivec3(floor((position + body.Half.xyz) / CellEdge(level)));
}

uint Spread(uint x) {
	x &= 0x3FFu;
	x = (x | x << 16u) & 0x030000FFu;
	x = (x | x << 8u) & 0x0300F00Fu;
	x = (x | x << 4u) & 0x030C30C3u;
	return (x | x << 2u) & 0x09249249u;
}

// Neighbouring cells get neighbouring entries, which keeps a body's partners
// close to it in memory.
uint CellKey(ivec3 cell, uint level) {
	uvec3 c = uvec3(cell);
	return ((Spread(c.x) | Spread(c.y) << 1u | Spread(c.z) << 2u) + level * 0x9E3779B1u) & body.Step.z;
}
