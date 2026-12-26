// engine/vertex: what an authored `void Vertex(inout VertexInput v)` is written
// against. It runs in every pass that draws the surface, shadows and the motion
// image included, after skinning and in world space, so wind, inflation and
// contact move the shadow with the body.
//
// What it leaves in `Attribute` is what the Surface reads in `Attributes`.

#include "engine-noise.glsl"
#include "wind-sway.glsl"

struct VertexInput {
	vec3 Position;      // world
	vec3 Normal;        // world, unit length
	vec2 UV;
	vec4 Attribute[4];  // the editable mesh channels, zero on a packed mesh
	vec3 Origin;        // the instance's world position
	vec4 Rotation;      // the instance's turn, as a unit quaternion
	vec3 Local;         // Position from Origin before that turn, in metres
	float Time;         // seconds
	vec3 Wind;          // along the ground at the eye, metres a second
};

// The material's values, under the name a surface's parameters read.
#ifdef VERTEX_MOTION
// A motion stage runs the author's Vertex twice, the second time with what it read
// last frame, so it reads a copy that can be exchanged; see `LoadPreviousValues`.
struct VertexState {
	vec4 Parameter0;
	vec4 Parameter1;
	vec4 Parameter2;
	vec4 Parameter3;
	vec4 ParameterState;
	vec4 View;
};
layout(set = 1, binding = VERTEX_VALUES_BINDING) uniform VertexValues {
	VertexState Drawn;
} vertexValues;
VertexState lighting = vertexValues.Drawn;

// Takes the author's parameters out of `lighting`.
void ReadVertexParameters();
#else
layout(set = 1, binding = VERTEX_VALUES_BINDING) uniform VertexValues {
	vec4 Parameter0;
	vec4 Parameter1;
	vec4 Parameter2;
	vec4 Parameter3;
	vec4 ParameterState;
	// x seconds, yz the wind along x and z.
	vec4 View;
} lighting;
#endif

void Vertex(inout VertexInput v);

vec3 TurnToWorld(vec4 turn, vec3 direction) {
	vec3 twice = 2.0 * cross(turn.xyz, direction);
	return direction + turn.w * twice + cross(turn.xyz, twice);
}

// Moves the vertex by `offset`, in the part's space.
void MoveLocal(inout VertexInput v, vec3 offset) {
	v.Local += offset;
	v.Position += TurnToWorld(v.Rotation, offset);
}

// Grows the part outward from its origin by `height` metres. Away from the origin
// and not along the normal, so a box's faces stay joined.
void Inflate(inout VertexInput v, float height) {
	MoveLocal(v, v.Local / max(length(v.Local), 1e-4) * height);
}

// Moves the vertex as the wind moves the engine's plants. `root` is where the thing it belongs
// to stands, `height` how tall that is, and `lean` and `shake` how far this vertex goes in a
// wind of 10 m/s, all in metres. A vertex that must stay joined to another needs the same values.
void Blow(inout VertexInput v, vec3 root, float height, float lean, float shake) {
	float speed = length(v.Wind);
	if (speed < 0.01) return;
	float phase = fract(sin(dot(root.xz, vec2(12.9898, 78.233))) * 43758.5453);
	v.Position += WindSway(vec4(v.Wind / speed, speed * 0.1), root.xz, v.Position, max(height, 0.01), lean, shake, phase, 0.0, v.Time);
}

// Hands `engine/look` the part's space. Call it after the last move.
void PassObjectSpace(inout VertexInput v) {
	v.Attribute[2] = v.Rotation;
	v.Attribute[3] = vec4(v.Local, 0.0);
}

// Runs the author's Vertex over one engine vertex.
void EngineAuthoredVertex(
	inout vec3 position, inout vec3 normal, inout vec2 uv, inout vec4 attributes[4], vec3 origin, vec4 rotation
) {
	VertexInput v;
	v.Position = position;
	v.Normal = normal;
	v.UV = uv;
	v.Attribute = attributes;
	v.Origin = origin;
	v.Rotation = rotation;
	v.Local = TurnToWorld(vec4(-rotation.xyz, rotation.w), position - origin);
	v.Time = lighting.View.x;
	v.Wind = vec3(lighting.View.y, 0.0, lighting.View.z);
	Vertex(v);
	position = v.Position;
	normal = normalize(v.Normal);
	uv = v.UV;
	attributes = v.Attribute;
}

#ifdef VERTEX_MOTION
// Where the author's Vertex puts a vertex, from its instance's origin as `offset` is.
vec3 AuthoredOffset(vec3 origin, vec4 rotation, vec3 offset, vec3 normal, inout vec2 uv, vec4 attributes[4]) {
	vec3 still = origin + offset, moved = still;
	EngineAuthoredVertex(moved, normal, uv, attributes, origin, rotation);
	return offset + moved - still;
}
#endif
