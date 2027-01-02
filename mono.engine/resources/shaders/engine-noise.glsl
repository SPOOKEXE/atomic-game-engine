// Hashes and noise `engine/vertex` and `engine/look` share, so a Vertex and the
// Surface over it can agree on one displacement.
#ifndef ENGINE_NOISE
#define ENGINE_NOISE

// Seats of strands and pieces lie in rows. Turned like this no row runs along an axis, or a ball would show it.
const mat3 SHELL_TURN = mat3(0.36, 0.48, -0.8, -0.8, 0.6, 0.0, 0.48, 0.64, 0.6);

// The two ways along the skin that the shape of a piece is laid out in. `normal` is turned.
void ScatterFrame(vec3 normal, out vec3 right, out vec3 ahead) {
	right = normalize(cross(normal, abs(normal.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
	ahead = cross(normal, right);
}

// The pictures of `scatter-shapes.comp`: a row for each piece and variant, a tile for each layer from
// its foot up. `ScatterShapes.hpp` has the same numbers.
const float SCATTER_SHAPE_LAYERS = 32.0, SCATTER_SHAPE_LEVELS = 4.0, SCATTER_SHAPE_SLOPE = 2.5;
const uint SCATTER_SHAPE_VARIANTS = 2u;
// How many layers a baked leaf goes down from its surface, and how many cells off a blade's root may be.
const float SCATTER_SHAPE_DEEP = 2.1, SCATTER_SHAPE_NEAR = 1.5;
// How many slices of a piece one quad shows, each a step further down the line of sight. As in
// ScatterShapes.hpp. A pixel of a quad costs far more than a look into a sheet.
const float SCATTER_SLICES = 8.0;
// How much the scales of a stack differ in height, as a share of it.
const float SCATTER_SCALE_UNEVEN = 0.22;

float LookHash(vec3 p) {
	p = fract(p * 0.1031);
	p += dot(p, p.zyx + 31.32);
	return fract((p.x + p.y) * p.z);
}

vec3 LookHash3(vec3 p) {
	p = fract(p * vec3(0.1031, 0.1030, 0.0973));
	p += dot(p, p.yxz + 33.33);
	return fract((p.xxy + p.yxx) * p.zyx);
}

// The nearest seat of a jittered grid of unit cells: the way to it along the skin in xyz
// and its own random number in w. Seats are in space and not on the skin, so those that
// lie off it count as further away and stand lower. `scatter` is how far a seat may stand
// from the middle of its cell, as a share of it.
vec4 ShellSeat(vec3 p, vec3 normal, float scatter) {
	vec3 corner = floor(p - 0.5);
	vec4 seat = vec4(0.0);
	float best = 1e9;
	vec3 chosen = corner;
	for (int index = 0; index < 8; index++) {
		vec3 cell = corner + vec3(index & 1, index >> 1 & 1, index >> 2);
		vec3 to = cell + 0.5 + (LookHash3(cell) - 0.5) * scatter - p;
		float off = dot(to, normal);
		vec3 along = to - normal * off;
		float far = dot(along, along) + off * off * 0.4;
		if (far >= best) continue;
		best = far;
		seat.xyz = along;
		chosen = cell;
	}
	seat.w = LookHash(chosen + 71.0);
	return seat;
}

// Value noise, 0 to 1.
float LookNoise(vec3 p) {
	vec3 cell = floor(p);
	vec3 f = p - cell;
	f = f * f * (3.0 - 2.0 * f);
	// `LookHash` of the eight corners, x fastest, then y. They share most of it, so each step is
	// done once per plane or line of them: a driver pastes this function in at every call, and
	// takes seconds over a shader with a hundred.
	precise vec2 x = fract(vec2(cell.x, cell.x + 1.0) * 0.1031);
	precise vec2 y = fract(vec2(cell.y, cell.y + 1.0) * 0.1031);
	precise vec2 z = fract(vec2(cell.z, cell.z + 1.0) * 0.1031);
	precise vec4 xz = x.xyxy * (z.xxyy + 31.32) + z.xxyy * (x.xyxy + 31.32);
	precise vec4 yy = (y * (y + 31.32)).xxyy;
	precise vec4 xy = x.xyxy + y.xxyy;
	precise vec4 nearSum = xz.xyxy + yy;
	precise vec4 farSum = xz.zwzw + yy;
	precise vec4 near = fract((xy + 2.0 * nearSum) * (z.x + nearSum));
	precise vec4 far = fract((xy + 2.0 * farSum) * (z.y + farSum));
	// Not `mix`, and `precise`: a driver may join the last step of the hashes with what
	// follows them, and not for all corners alike. A corner then has another value in each
	// of the two cells that share it, now and then 0 in one and 1 in the other, and the
	// noise ends there in a line.
	precise vec4 level = near + (far - near) * f.z;
	precise vec2 line = level.xy + (level.zw - level.xy) * f.y;
	precise float value = line.x + (line.y - line.x) * f.x;
	return value;
}

// How far a rock's cut faces leave of the radius along the unit `direction`.
// `face` is the normal of the face cut there, or `direction` where none is.
float LookFacets(vec3 direction, out vec3 face) {
	float kept = 1.0;
	face = direction;
	for (int index = 0; index < 11; index++) {
		float y = 1.0 - (float(index) + 0.5) * 2.0 / 11.0;
		float turn = float(index) * 2.39996 + 0.6;
		vec3 normal = vec3(cos(turn) * sqrt(1.0 - y * y), y, sin(turn) * sqrt(1.0 - y * y));
		float cut = 0.8 + 0.13 * LookHash(vec3(index, 3.0, 7.0));
		float along = dot(direction, normal);
		if (along > 0.01 && cut / along < kept) {
			kept = cut / along;
			face = normal;
		}
	}
	return kept;
}
#endif
