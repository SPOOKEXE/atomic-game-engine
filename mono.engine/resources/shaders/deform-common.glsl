// What every `deform-*.comp` kernel of the post-skin deformation stage shares:
// the uniform block, the packed topology and rest buffers at set 0 bindings 0
// and 1, quaternion rotation and the contactor distance functions.
//
// `scene::meshdeform` (MeshDeformKernels.cpp) is the CPU reference of every
// kernel; the arithmetic here follows it line for line, so a change to one is
// a change to both. Every per-vertex or per-triangle result is a gather over
// lists the CPU built once, never a scatter, so it does not depend on order.

#ifndef DEFORM_COMMON_GLSL
#define DEFORM_COMMON_GLSL

// Words of the topology header, paired with `MeshDeformTopology.cpp`.
#define TOPOLOGY_VERTICES 0
#define TOPOLOGY_TRIANGLES 1
#define TOPOLOGY_CORNERS 2
#define TOPOLOGY_GROUP 3
#define TOPOLOGY_TRIANGLE_START 4
#define TOPOLOGY_TRIANGLE_RING 5
#define TOPOLOGY_NORMAL_START 6
#define TOPOLOGY_NORMAL_RING 7
#define TOPOLOGY_NEIGHBOUR_START 8
#define TOPOLOGY_NEIGHBOUR_RING 9
#define TOPOLOGY_NEIGHBOUR_WEIGHT 10
#define TOPOLOGY_VERTEX_AREA 11
#define TOPOLOGY_BOUNDARY 12
#define TOPOLOGY_RESERVED 13
#define TOPOLOGY_BEND_START 14
#define TOPOLOGY_BEND_RING 15
#define TOPOLOGY_BEND_REST 16
#define TOPOLOGY_EDGE_REST 17
#define TOPOLOGY_BASE_TRIANGLE 18
#define TOPOLOGY_BARYCENTRIC 19
#define TOPOLOGY_COORDINATES 20
#define TOPOLOGY_PINNED 21
#define TOPOLOGY_COARSE_CORNERS 22

layout(set = 0, binding = 0, std430) readonly buffer TopologyWords {
	uint words[];
} topology;

// Three per vertex: rest position (in the instance's scaled rigid frame), rest
// normal, and the UV in xy.
layout(set = 0, binding = 1, std430) readonly buffer RestRows {
	vec4 rows[];
} rest;

layout(set = 2, binding = 0) uniform DeformUniforms {
	// The drawn instance's translation, rotation (xyzw) and scale, as `ToGpu`
	// packs them, and w of Scale the frame's seconds.
	vec4 Position;
	vec4 Rotation;
	vec4 Scale;
	// x vertices, y triangles, z first vertex in the mesh table, w palette joints.
	uvec4 Counts;
	// Kernel-specific selectors and settings.
	uvec4 Slots;
	uvec4 More;
	vec4 A;
	vec4 B;
	vec4 C;
	vec4 D;
} deform;

uint TopologyAt(uint field) {
	return topology.words[field];
}

uint TopologyWord(uint field, uint index) {
	return topology.words[topology.words[field] + index];
}

float TopologyFloat(uint field, uint index) {
	return uintBitsToFloat(topology.words[topology.words[field] + index]);
}

uvec3 TriangleCorners(uint triangle) {
	uint at = topology.words[TOPOLOGY_CORNERS] + triangle * 3u;
	return uvec3(topology.words[at], topology.words[at + 1u], topology.words[at + 2u]);
}

vec3 RotateByQuaternion(vec4 quaternion, vec3 point) {
	vec3 twice = 2.0 * cross(quaternion.xyz, point);
	return point + quaternion.w * twice + cross(quaternion.xyz, twice);
}

vec4 ConjugateQuaternion(vec4 quaternion) {
	return vec4(-quaternion.xyz, quaternion.w);
}

vec3 SafeNormalize(vec3 v, vec3 fallback) {
	float length2 = dot(v, v);
	return length2 > 1e-40 ? v * inversesqrt(length2) : fallback;
}

// Contactor rows: four vec4 each, paired with `MeshDeformStage.cpp`.
//   0: position.xyz, shape (0 sphere, 1 capsule, 2 box, 3 plane, 4 field)
//   1: rotation quaternion xyzw
//   2: half extent.xyz (box), radius
//   3: half length, brick first float, brick resolution, cell
//   (a field brick's minimum corner is the next contactor-sized row: 4)
#define CONTACTOR_ROWS 5
#define SHAPE_SPHERE 0u
#define SHAPE_CAPSULE 1u
#define SHAPE_BOX 2u
#define SHAPE_PLANE 3u
#define SHAPE_FIELD 4u

float BoxDistance(vec3 p, vec3 halfExtent, out vec3 gradient) {
	vec3 q = abs(p) - halfExtent;
	vec3 outside = max(q, vec3(0.0));
	float outsideLength = length(outside);
	vec3 signs = vec3(p.x < 0.0 ? -1.0 : 1.0, p.y < 0.0 ? -1.0 : 1.0, p.z < 0.0 ? -1.0 : 1.0);
	if (outsideLength > 0.0) {
		gradient = outside / outsideLength * signs;
		return outsideLength;
	}
	int axis = 0;
	if (q.y > q[axis]) axis = 1;
	if (q.z > q[axis]) axis = 2;
	gradient = vec3(0.0);
	gradient[axis] = signs[axis];
	return q[axis];
}

#endif
