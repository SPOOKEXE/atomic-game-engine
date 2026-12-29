// The world's colliders as device bodies meet them: R08's trees, as
// `ray-scene.glsl` lays them out, a row for each collider by its instance slot,
// and the pairs of a body and a collider one step found. `BodyWorld.hpp` fills
// the first two.

// Matched by `ray-scene.glsl`, whose buffers these are.
struct WorldNode {
	vec4 Low;  // w first child or item (bits)
	vec4 High; // w item count in its low half, 0 for an inner node (bits)
};
uint WorldCount(WorldNode node) {
	return floatBitsToUint(node.High.w) & 0xffffu;
}
struct WorldInstance {
	vec4 Rows[3];
	vec4 Position; // w the mesh's first node (bits)
	uvec4 Where;   // first triangle, first material, mask, unused
};
struct WorldTriangle {
	vec4 A; // w the triangle's index in its mesh (bits)
	vec4 B; // w its material run, which holds its edges (bits)
	vec4 C;
};

const uint COLLIDES = 64u;
const uint COLLIDER_NONE = 0u;
const uint COLLIDER_SPHERE = 1u;
const uint COLLIDER_CONVEX = 2u;
const uint COLLIDER_CAPSULE = 3u;
const uint COLLIDER_MESH = 5u;
// Bits of a triangle's run: its edges from the front, from the back, closed.
const uint EDGES_BACK_SHIFT = 3u;
const uint MESH_CLOSED = 64u;

// `BodyCollider` in BodyWorld.hpp, in the world's axes.
struct WorldCollider {
	vec4 Position; // w friction
	vec4 Rotation;
	vec4 Scale; // w restitution
	vec4 Linear;
	vec4 Angular;
	uvec4 Info; // kind, shape row, layer, unused
};

// A body and a collider that may touch this step. For a triangle its corners in
// the field's frame, with its run in `A.w`.
struct WorldPair {
	// Active index, collider slot, triangle row plus one or zero, active index
	// last step.
	uvec4 Info;
	vec4 A;
	vec4 B;
	vec4 C;
};

// Pairs kept for each body simulated, and most one body may have.
const uint WORLD_PAIRS_PER_BODY = 4u;
const uint WORLD_PAIRS_OF_ONE = 32u;

vec3 FieldPoint(vec3 world) {
	return RotateBack(body.Turn, world - body.Origin.xyz);
}

vec3 WorldPoint(vec3 field) {
	return body.Origin.xyz + Rotate(body.Turn, field);
}
