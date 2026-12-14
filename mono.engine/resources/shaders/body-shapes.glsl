// The field's shape table, as `BodyShapes.hpp` fills it. Define
// `BODY_SHAPES_BINDING` first.

const uint BODY_SPHERE = 1u;
const uint BODY_BOX = 2u;
const uint BODY_CAPSULE = 3u;
const uint BODY_HULL = 4u;
const uint BODY_HULL_POINTS = 24u;
const uint BODY_HULL_FACES = 44u;
const uint BODY_HULL_EDGES = 66u;

struct BodyShape {
	uint Kind, PointCount, FaceCount, EdgeCount;
	// Radius and half segment of a round shape; w the bounding radius.
	vec4 Size;
	// Principal inertia per kilogram, and the mass.
	vec4 Inertia;
	// Layer, event mask, event bits, impulse threshold.
	uvec4 Report;
	// Colour and smallest scale.
	vec4 Look;
	vec4 Turn;
	vec4 Centre;
	vec4 Points[BODY_HULL_POINTS];
	vec4 Planes[BODY_HULL_FACES];
	uint Faces[BODY_HULL_FACES];
	uint Edges[BODY_HULL_EDGES + 2u];
	uint Loops[36];
};

layout(set = 0, binding = BODY_SHAPES_BINDING, std430) readonly buffer BodyShapes {
	BodyShape rows[];
} shapes;

bool IsRound(uint kind) {
	return kind == BODY_SPHERE || kind == BODY_CAPSULE;
}

uint LoopCorner(uint shape, uint index) {
	return shapes.rows[shape].Loops[index >> 2u] >> (index & 3u) * 8u & 0xFFu;
}
