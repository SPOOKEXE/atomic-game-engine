#version 450
#extension GL_GOOGLE_include_directive : require

// One mesh for every particle of an emitter that has an `effects::ParticleMesh`.
// Slot 0 is the mesh, slot 1 the pool's own instance stream, one row a particle.
// A dead particle has no size, so its mesh is a point and covers nothing.

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;
layout(location = 3) in vec3 inPlace;
layout(location = 4) in uint inSize;
layout(location = 5) in uint inRotationAndCell;
layout(location = 6) in uint inColour;

layout(set = 1, binding = 0) uniform Frame {
	mat4 ViewProjection;
	// xyz: the middle of the mesh. w: one over its longest side.
	vec4 Mesh;
	// xyz: the axis it turns about. w: 0 each particle's own attitude, 1 that axis,
	// 2 its up along the velocity, 3 its front along the velocity.
	vec4 Spin;
	// x: the share of all particles that is thinned out.
	vec4 Thin;
} frame;

layout(location = 0) out vec3 outNormal;
layout(location = 1) out vec2 outTexCoord;
layout(location = 2) out vec3 outWorld;
layout(location = 3) flat out vec4 outColour;

#include "particle-direction.glsl"
#include "particle-thinning.glsl"

vec4 About(vec3 axis, float angle) {
	return vec4(axis * sin(angle * 0.5), cos(angle * 0.5));
}

// The shortest turn from one direction to another.
vec4 Between(vec3 from, vec3 to) {
	float cosine = dot(from, to);
	if (cosine < -0.9999) return vec4(1.0, 0.0, 0.0, 0.0);
	return normalize(vec4(cross(from, to), 1.0 + cosine));
}

vec4 Then(vec4 first, vec4 second) {
	return vec4(
		second.w * first.xyz + first.w * second.xyz + cross(second.xyz, first.xyz),
		second.w * first.w - dot(second.xyz, first.xyz)
	);
}

vec3 Turned(vec4 turn, vec3 value) {
	return value + 2.0 * cross(turn.xyz, cross(turn.xyz, value) + turn.w * value);
}

void main() {
	const float SIZE_SCALE = 64.0 / 65535.0;
	vec2 size = vec2(float(inSize & 0xFFFFu), float(inSize >> 16u)) * SIZE_SCALE
		* ParticleKept(uint(gl_InstanceIndex), frame.Thin.x);
	vec3 stretch = max(size.xyx, vec3(1e-6));
	float angle = float(inRotationAndCell & 0xFFFFu) * (6.2831853 / 65536.0);
	uint cell = inRotationAndCell >> 16u;

	vec4 turn;
	if (frame.Spin.w < 0.5) {
		// Another direction out of the same sixteen bits, so the mesh does not spin
		// about its own up like a top.
		vec3 axis = UnpackDirection((cell * 40503u + 12345u) & 0xFFFFu);
		turn = Then(Between(vec3(0.0, 1.0, 0.0), UnpackDirection(cell)), About(axis, angle));
	} else if (frame.Spin.w < 1.5) {
		turn = About(frame.Spin.xyz, angle);
	} else {
		vec3 own = frame.Spin.w < 2.5 ? vec3(0.0, 1.0, 0.0) : vec3(0.0, 0.0, -1.0);
		turn = Then(About(own, angle), Between(own, UnpackDirection(cell)));
	}

	vec3 local = (inPosition - frame.Mesh.xyz) * frame.Mesh.w * stretch;
	vec3 world = inPlace + Turned(turn, local);
	outNormal = Turned(turn, normalize(inNormal / stretch));
	outTexCoord = inTexCoord;
	outWorld = world;
	outColour = unpackUnorm4x8(inColour);
	gl_Position = frame.ViewProjection * vec4(world, 1.0);
}
