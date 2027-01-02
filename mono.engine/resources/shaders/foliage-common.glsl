// Rows the foliage passes share with `render/src/foliage/FoliageDevice.hpp`.

// One plant, as `scene::FoliageInstance` lays it out.
struct FoliagePlant {
	vec4 PositionScale;
	// The turn as signed 16 bit x y z w, the tint, then wind weight and phase.
	uvec4 Packed;
};

// One batch in one frame.
struct FoliageBatch {
	// Where its field stands and how it is turned.
	vec4 Position;
	vec4 Rotation;
	// The first plant, how many, and the species row.
	uvec4 Range;
	// The box round the origins of its plants in the field's frame, with the scales of the
	// smallest and the largest.
	vec4 Low;
	vec4 High;
};

struct FoliageSpecies {
	// The middle of the mesh from the plant's origin, and its radius.
	vec4 Centre;
	// Metres at which each level after the first starts, for scale one.
	vec4 Starts;
	// Height, reach from the trunk, metres past which it is hidden, and the share
	// of a level's distance it fades over.
	vec4 Shape;
	// Metres of lean and of flutter in a wind of 10 m/s, how far a character pushes
	// it over, 0 to 1, and how far that takes it out of its sphere.
	vec4 Wind;
	// How many levels there are, the first one's bucket, and how many of them are
	// meshes. One more than those is the impostor. Last, as the bits of a float, the seconds a
	// way through it stays.
	uvec4 Levels;
	// The middle of the ball its leaves fill, and how fast light fades in it, for a
	// metre at scale one. Nought is a plant that does not shade itself.
	vec4 Crown;
	// One over the half axes of that ball. Last, for low plants, how far away their
	// leaves still hide the sun from each other by how open they are. Nought is a plant
	// whose leaves do not.
	vec4 Shrink;
};

// A visible plant's second word: its batch, how far its fade has come, and
// whether it is the level coming in.
const uint FOLIAGE_BATCH_MASK = 0xFFFFFu;
const uint FOLIAGE_FADE_STEPS = 63u;
// In a fade, that it is of a shade and not of a level: how much of it is gone.
const uint FOLIAGE_THINNED = 128u;
// In a fade, that no other level comes in for this one: the plant ends here. See `FoliageGone`.
const uint FOLIAGE_ENDS = 256u;
// `render::MAXIMUM_FOLIAGE_TREADS`.
const uint FOLIAGE_TREADS = 16u;

vec4 FoliageRotation(uvec4 packed) {
	return normalize(vec4(unpackSnorm2x16(packed.x), unpackSnorm2x16(packed.y)));
}

vec3 FoliageTurn(vec4 quaternion, vec3 point) {
	return point + 2.0 * cross(quaternion.xyz, cross(quaternion.xyz, point) + quaternion.w * point);
}
