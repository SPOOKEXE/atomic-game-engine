// One projected decal, as `render/src/nodes/DecalPack.hpp` packs it.
struct DecalRow {
	// xyz: the box's local axes in the world. w: its half extent on each.
	vec4 AxisX;
	vec4 AxisY;
	vec4 AxisZ;
	// xyz: its centre in the world. w: opacity.
	vec4 Centre;
	// w: how far the surface's colour is replaced.
	vec4 Colour;
	// w: how far its roughness and metalness are replaced.
	vec4 Emission;
	// Roughness, metalness, the normal's weight, and how far it turns to the axis.
	vec4 Surface;
	// Depth fade, edge fade, and the cosines where the angle fade starts and ends.
	vec4 Fades;
	// x: flipbook cell scale. yz: its offset. w: 1 for an ellipse.
	vec4 Cell;
	// One bit per receiver class it paints.
	uvec4 Classes;
	// x: which maps are bound. The rest are floats: how much deeper the box is for
	// ground, metres a tile of its maps, and how far it thins out by their alpha.
	uvec4 Maps;
};

// Metres added to each end of the box where it meets smooth ground, which is drawn
// that far from its true place at a distance.
float DecalSlack(DecalRow row) {
	return uintBitsToFloat(row.Maps.y);
}

// Metres one copy of the maps covers. Zero stretches one over the whole box.
float DecalTile(DecalRow row) {
	return uintBitsToFloat(row.Maps.z);
}

// 0 fades where the decal thins out, 1 leaves out what has the lowest alpha first.
float DecalHeightMix(DecalRow row) {
	return uintBitsToFloat(row.Maps.w);
}

const uint DECAL_COLOUR_MAP = 1u;
const uint DECAL_NORMAL_MAP = 2u;
const uint DECAL_ROUGHNESS_MAP = 4u;
const uint DECAL_METALNESS_MAP = 8u;
const uint DECAL_EMISSIVE_MAP = 16u;
