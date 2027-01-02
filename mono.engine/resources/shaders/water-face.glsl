// A surface of water that is not level: the sides and the bottom of a box of it, and water that
// was painted. Every pass that draws one takes these from here.
//
// Before this, include water-shape.glsl and water-micro-normal.glsl and declare the uniform
// blocks `view` and `body`.

#ifndef WATER_FACE_GLSL
#define WATER_FACE_GLSL

// How far a surface that faces along `normal` counts as such, 0 for a level one.
float WaterSideways(vec3 normal) {
	if (WaterPainted(body.Row)) return 1.0 - smoothstep(0.5, 0.9, normal.y);
	return WaterEnclosed(body.Row) ? 1.0 - smoothstep(0.5, 0.85, normal.y) : 0.0;
}

// Whether a pixel of painted water is seen from the air. The triangles say it, since the normal
// between their corners may lean over its rim. A mirror turns them over.
bool WaterFromAir() {
	mat4 lens = view.Row.ViewProjection;
	vec3 ahead = vec3(lens[0].w, lens[1].w, lens[2].w);
	if (dot(ahead, ahead) < 1e-12) ahead = -vec3(lens[0].z, lens[1].z, lens[2].z);
	vec3 right = vec3(lens[0].x, lens[1].x, lens[2].x), up = vec3(lens[0].y, lens[1].y, lens[2].y);
	return gl_FrontFacing == (dot(cross(right, up), ahead) < 0.0);
}

// The normal of a face with small ripples that wander over it. There is no wind on it and no
// current along it, so they are the same on every side.
//
// @param spread As `WaterMicroNormal` gives it.
vec3 WaterFaceNormal(vec3 world, vec3 face, float footprint, out float spread) {
	const vec2 BREEZE = vec2(1.7, 1.1);
	vec3 along = abs(face.y) > 0.99 ? vec3(1.0, 0.0, 0.0) : normalize(cross(vec3(0.0, 1.0, 0.0), face));
	vec3 down = cross(face, along);
	vec3 rippled = WaterMicroNormal(vec3(dot(world, along), 0.0, dot(world, down)), vec3(0.0, 1.0, 0.0), vec2(0.0),
		vec3(0.0), BREEZE, 0.0, view.Row.Eye.w, footprint, 0.6 * body.Row.Look.z, spread);
	return along * rippled.x + face * rippled.y + down * rippled.z;
}

// Metres of water that sight from the air goes through behind a face, until it is out on the other
// side. Light that meets a wall at a slant is mirrored by it from within, so sight that goes in close
// to an edge still crosses the whole box, and shows what is behind it the other way round.
//
// @param leaves Where it comes out.
// @param onward The way it goes on from there.
float WaterAcross(vec3 world, vec3 eye, vec3 normal, out vec3 leaves, out vec3 onward) {
	// The least share of a ray along the normal of a wall that lets it out, for water.
	const float OPEN = 0.661;
	vec3 bent = refract(-eye, dot(normal, eye) < 0.0 ? -normal : normal, 1.0 / 1.333);
	vec4 axes = body.Row.Axes;
	vec3 halves = max(vec3(body.Row.Extent.x, body.Row.Place.w * 0.5, body.Row.Extent.y), vec3(1e-3));
	vec3 at = vec3(WaterToLocal(body.Row, world.xz), world.y - body.Row.Place.y + halves.y).xzy;
	vec3 along = vec3(dot(bent.xz, axes.xy), bent.y, dot(bent.xz, axes.zw));
	onward = vec3(dot(eye.xz, axes.xy), eye.y, dot(eye.xz, axes.zw)) * -1.0;
	float length_ = 1e6;
	for (int axis = 0; axis < 3; axis++)
		if (abs(along[axis]) >= OPEN)
			length_ = min(length_, max((halves[axis] * sign(along[axis]) - at[axis]) / along[axis], 0.0));
	leaves = at + along * length_;
	for (int axis = 0; axis < 3; axis++) {
		if (abs(along[axis]) >= OPEN) continue;
		float walls = (leaves[axis] / halves[axis] + 1.0) * 0.5, over = floor(walls);
		bool mirrored = mod(over, 2.0) > 0.5;
		leaves[axis] = ((mirrored ? 1.0 - (walls - over) : walls - over) * 2.0 - 1.0) * halves[axis];
		if (mirrored) onward[axis] = -onward[axis];
	}
	leaves = vec3(body.Row.Place.x + axes.x * leaves.x + axes.z * leaves.z, leaves.y + body.Row.Place.y - halves.y,
		body.Row.Place.z + axes.y * leaves.x + axes.w * leaves.z);
	onward = vec3(axes.x * onward.x + axes.z * onward.z, onward.y, axes.y * onward.x + axes.w * onward.z);
	return length_;
}

#endif
