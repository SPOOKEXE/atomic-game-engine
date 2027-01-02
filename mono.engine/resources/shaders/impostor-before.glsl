// What `impostor-velocity.frag` reads beside `impostor-square.glsl`'s: where the
// instance was last frame.
layout(location = 10) flat out vec3 outBeforeCentre;
layout(location = 11) flat out vec3 outBeforeHalf;
layout(location = 12) flat out vec4 outBeforeTurn;
layout(location = 13) out vec3 outBeforeLean;

void PlaceImpostorBefore(vec3 position, vec4 turn, vec3 scale) {
	outBeforeTurn = turn;
	outBeforeHalf = look.Half.xyz * scale;
	outBeforeCentre = position + ImpostorTurn(turn, look.Centre.xyz * scale);
}
