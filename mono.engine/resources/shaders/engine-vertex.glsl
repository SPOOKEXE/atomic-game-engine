// engine/vertex: what an authored `void Vertex(inout VertexInput v)` is written
// against. It runs in every pass that draws the surface, shadows included, after
// skinning and in world space, so wind, inflation and contact move the shadow
// with the body.
//
// What it leaves in `Attribute` is what the Surface reads in `Attributes`.

#include "engine-noise.glsl"

struct VertexInput {
	vec3 Position;      // world
	vec3 Normal;        // world, unit length
	vec2 UV;
	vec4 Attribute[4];  // the editable mesh channels, zero on a packed mesh
	vec3 Origin;        // the instance's world position
	vec4 Rotation;      // the instance's turn, as a unit quaternion
	vec3 Local;         // Position from Origin before that turn, in metres
	float Time;         // seconds
};

// The material's values, under the name a surface's parameters read.
layout(set = 1, binding = VERTEX_VALUES_BINDING) uniform VertexValues {
	vec4 Parameter0;
	vec4 Parameter1;
	vec4 Parameter2;
	vec4 Parameter3;
	vec4 ParameterState;
	// x seconds.
	vec4 View;
} lighting;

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
	Vertex(v);
	position = v.Position;
	normal = normalize(v.Normal);
	uv = v.UV;
	attributes = v.Attribute;
}
