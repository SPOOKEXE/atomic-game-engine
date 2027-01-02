// How the ways round a baked probe lie on a square, folded as an octahedron. `FromProbe` of
// path-trace.comp has the other way.

// A direction on the unit square, and the square's middle is up.
vec2 ProbeSquare(vec3 direction) {
	direction /= abs(direction.x) + abs(direction.y) + abs(direction.z);
	vec2 at = direction.xz;
	if (direction.y < 0.0)
		at = (1.0 - abs(at.yx)) * vec2(at.x >= 0.0 ? 1.0 : -1.0, at.y >= 0.0 ? 1.0 : -1.0);
	return at * 0.5 + 0.5;
}
