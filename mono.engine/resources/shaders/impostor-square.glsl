// The vertex half of drawing an impostor: a square that faces the eye in the
// atlas's own space and holds the mesh's sphere, for `impostor-look.glsl` to look
// into. Six vertices, without a buffer.
#include "impostor-common.glsl"
#include "scene-depth.glsl"

layout(set = 1, binding = 1) uniform Look {
	// The eye, with one in w, or the way to a flat eye with nought.
	vec4 Eye;
	// The middle of the mesh, and what squeezes it into the atlas. One in the first's w
	// says that the near plane may stand anywhere, as in a mirror's picture or a doorway's.
	// The second's w is `ImpostorAtlas::Thin`.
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
// `ImpostorAtlas::Thin`, for `ImpostorGap`.
layout(location = 14) flat out float outThin;

// From the middle of the square to its sides, in the world.
vec3 squareAcross, squareUpward;
vec2 squareCorner;
// From the eye to this corner, or the way a flat eye looks, and the share of that from the square to
// the plane through the middle.
vec3 squareSight;
float squareBehind;

// @return Where the corner is in the world.
vec3 PlaceImpostor(vec3 position, vec4 turn, vec3 scale) {
	outTurn = turn;
	outHalf = look.Half.xyz * scale;
	outThin = look.Half.w;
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
	squareCorner = vec2(corner == 1 || corner == 3 ? 1.0 : -1.0, corner >= 2 ? 1.0 : -1.0);
	squareAcross = ImpostorTurn(turn, right * outHalf);
	squareUpward = ImpostorTurn(turn, up * outHalf);
	outPoint = forward + right * squareCorner.x + up * squareCorner.y;
	squareSight = ImpostorTurn(turn, (outPoint * look.Eye.w - outEye.xyz) * outHalf);
	squareBehind = look.Eye.w > 0.5 ? 1.0 / max(length(toEye) - 1.0, 0.1) : 1.0;
	return outCentre + ImpostorTurn(turn, outPoint * outHalf);
}

// How far a point is past the near plane, or a step goes that way.
float PastNear(vec4 clip) {
	return (clip.z - DEPTH_NEAR * clip.w) * (DEPTH_FAR - DEPTH_NEAR);
}

// Where a corner goes. The square stands in front of the thing, so the plane of a mirror
// or a doorway may cut it where the thing itself is past the plane. Then all of it lies
// on that plane. What the plane cuts itself is drawn as a mesh.
vec4 ProjectImpostor(mat4 viewProjection, vec3 world) {
	vec4 clip = viewProjection * vec4(world, 1.0);
	if (look.Centre.w < 0.5) return clip;
	vec4 across = viewProjection * vec4(squareAcross, 0.0), upward = viewProjection * vec4(squareUpward, 0.0);
	float middle = PastNear(clip - across * squareCorner.x - upward * squareCorner.y);
	if (middle < abs(PastNear(across)) + abs(PastNear(upward))) clip.z = DEPTH_NEAR * clip.w;
	return clip;
}

// As `ProjectImpostor`, with the depth of the plane through the thing's middle that faces the eye,
// for what no pixel writes a depth of its own for (`IMPOSTOR_PLANE`). On the screen the square stays
// where it is: the plane is met further along the same lines from the eye.
vec4 ProjectImpostorPlane(mat4 viewProjection, vec3 world) {
	vec4 clip = viewProjection * vec4(world, 1.0);
	float further = (viewProjection * vec4(squareSight, 0.0)).z * squareBehind;
	clip.z = (clip.z + further) / (1.0 + squareBehind * look.Eye.w);
	if (look.Centre.w > 0.5 && PastNear(clip) < 0.0) clip.z = DEPTH_NEAR * clip.w;
	return clip;
}
