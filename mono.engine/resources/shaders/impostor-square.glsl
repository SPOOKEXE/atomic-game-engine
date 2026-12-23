// The vertex half of drawing an impostor: a square that faces the eye in the
// atlas's own space and holds the mesh's sphere, for `impostor-look.glsl` to look
// into. Six vertices, without a buffer.
#include "impostor-common.glsl"

layout(set = 1, binding = 1) uniform Look {
	// The eye, with one in w, or the way to a flat eye with nought.
	vec4 Eye;
	// The middle of the mesh, and what squeezes it into the atlas.
	vec4 Centre;
	vec4 Half;
} look;

// The point on the square and the eye, both squeezed.
layout(location = 0) out vec3 outPoint;
layout(location = 1) flat out vec4 outEye;
layout(location = 2) flat out vec3 outTint;
layout(location = 3) flat out uint outFade;
layout(location = 4) flat out vec3 outCentre;
layout(location = 5) flat out vec3 outHalf;
layout(location = 6) flat out vec4 outTurn;
// What takes a normal of the mesh to one of the instance, before the turn.
layout(location = 7) flat out vec3 outShrink;
// How far this corner is from where it stands still.
layout(location = 8) out vec3 outLean;
layout(location = 9) flat out uvec3 outLabels;

// @return Where the corner is in the world.
vec3 PlaceImpostor(vec3 position, vec4 turn, vec3 scale) {
	outTurn = turn;
	outHalf = look.Half.xyz * scale;
	outCentre = position + ImpostorTurn(turn, look.Centre.xyz * scale);
	outShrink = min(scale.x, min(scale.y, scale.z)) / scale;
	vec3 toEye = look.Eye.xyz - outCentre * look.Eye.w;
	toEye = ImpostorTurn(vec4(-turn.xyz, turn.w), toEye) / outHalf;
	vec3 forward = normalize(toEye);
	outEye = look.Eye.w > 0.5 ? vec4(toEye, 1.0) : vec4(forward, 0.0);
	vec3 right, up;
	ImpostorBasis(forward, right, up);
	int corner = gl_VertexIndex < 3 ? gl_VertexIndex : 6 - gl_VertexIndex;
	// The square touches the front of the sphere, so what it holds is behind it.
	outPoint = forward + right * (corner == 1 || corner == 3 ? 1.0 : -1.0) + up * (corner >= 2 ? 1.0 : -1.0);
	return outCentre + ImpostorTurn(turn, outPoint * outHalf);
}
