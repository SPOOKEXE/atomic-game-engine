// Hashes and noise `engine/vertex` and `engine/look` share, so a Vertex and the
// Surface over it can agree on one displacement.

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

// Value noise, 0 to 1.
float LookNoise(vec3 p) {
	vec3 cell = floor(p);
	vec3 f = p - cell;
	f = f * f * (3.0 - 2.0 * f);
	vec4 near = vec4(LookHash(cell), LookHash(cell + vec3(1, 0, 0)), LookHash(cell + vec3(0, 1, 0)), LookHash(cell + vec3(1, 1, 0)));
	vec4 far = vec4(LookHash(cell + vec3(0, 0, 1)), LookHash(cell + vec3(1, 0, 1)), LookHash(cell + vec3(0, 1, 1)), LookHash(cell + vec3(1, 1, 1)));
	// Not `mix`, and `precise`: a driver may join the last step of the hashes with what
	// follows them, and not for all corners alike. A corner then has another value in each
	// of the two cells that share it, now and then 0 in one and 1 in the other, and the
	// noise ends there in a line.
	precise vec4 z = near + (far - near) * f.z;
	precise vec2 y = z.xy + (z.zw - z.xy) * f.y;
	precise float value = y.x + (y.y - y.x) * f.x;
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
