// How an octahedral impostor's atlas is laid out, for `ImpostorLibrary`'s bake
// and for whatever draws one.
//
// The atlas is a square of views of one mesh, each drawn flat from a point of the
// sphere round it. Its middle is straight above, neighbouring tiles are
// neighbouring directions, and its corners are all straight below.
//
// The mesh is squeezed first: its box becomes a cube, and the furthest vertex
// from the middle is one away. A straight line stays straight under that, so one
// atlas serves every size, stretch and turn of its mesh. Directions, points and
// heights here are in that squeezed space, and normals are in the mesh's own.
//
// The images are weighted by coverage, which is what lets their mips average
// leaves with the air between them:
//   colour   colour over IMPOSTOR_GAIN, coverage
//   surface  0.5 + 0.5 * normal, 0.5 + 0.5 * height toward the view's eye
//   traits   roughness or the light of what is leaf, metalness or the share that is
//            leaf, how open it is to the sky, and the share that takes the
//            instance's tint
const float IMPOSTOR_TILE = 64.0;
const float IMPOSTOR_VIEWS = 16.0;
// Vertex colours may pass one, which an 8 bit image cannot hold.
const float IMPOSTOR_GAIN = 2.0;
// Coverage below this is a gap, so an outline stands where the mesh's does.
const float IMPOSTOR_EDGE = 0.5;

// How light a colour is to the eye.
float ImpostorLight(vec3 colour) {
	return dot(colour, vec3(0.2126, 0.7152, 0.0722));
}

vec2 ImpostorFold(vec2 square) {
	return (1.0 - abs(square.yx)) * vec2(square.x < 0.0 ? -1.0 : 1.0, square.y < 0.0 ? -1.0 : 1.0);
}

// The unit direction toward the eye of one tile. `ImpostorAxesOf` in
// ImpostorLibrary.cpp is the same sum.
vec3 ImpostorDirection(vec2 tile) {
	vec2 square = tile / (IMPOSTOR_VIEWS - 1.0) * 2.0 - 1.0;
	float height = 1.0 - abs(square.x) - abs(square.y);
	if (height < 0.0) square = ImpostorFold(square);
	return normalize(vec3(square.x, height, square.y));
}

// Where a direction falls between the tiles.
vec2 ImpostorTile(vec3 direction) {
	direction /= max(abs(direction.x) + abs(direction.y) + abs(direction.z), 1e-6);
	vec2 square = direction.y < 0.0 ? ImpostorFold(direction.xz) : direction.xz;
	return clamp(square * 0.5 + 0.5, 0.0, 1.0) * (IMPOSTOR_VIEWS - 1.0);
}

// The right and up of a view's picture.
void ImpostorBasis(vec3 direction, out vec3 right, out vec3 up) {
	vec3 pole = abs(direction.y) > 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0);
	right = normalize(cross(pole, direction));
	up = cross(direction, right);
}

vec3 ImpostorTurn(vec4 quaternion, vec3 point) {
	return point + 2.0 * cross(quaternion.xyz, cross(quaternion.xyz, point) + quaternion.w * point);
}
