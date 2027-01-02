// How much light the rest of a plant leaves for one of its points.
//
// Its leaves are taken as an even haze in the ball of `FoliageSpecies::Crown`, so
// light fades with the way it goes through that ball. A shadow map's texel is too
// coarse to show a crown shading itself, and the mesh and the impostor of a plant
// both know where in the ball a point is, so they get the same answer.

// @param point   From the middle of the ball, over its half axes.
// @param towards A unit direction over the same.
// @return How far it goes through the ball that way, in metres at scale one.
float CrownSpan(vec3 point, vec3 towards) {
	float square = dot(towards, towards), along = dot(point, towards);
	float outside = dot(point, point) - 1.0;
	float reach = sqrt(max(along * along - square * outside, 0.0));
	return (outside > 0.0 ? (along < 0.0 ? 2.0 * reach : 0.0) : reach - along) / square;
}

// @param shrink  One over the half axes, for directions.
// @param toSun   A unit direction in the plant's own frame.
// @param density How fast light fades, for a metre at scale one.
// @return The share of the sun and of the sky that reaches the point.
vec2 CrownLight(vec3 point, vec3 shrink, vec3 toSun, float density) {
	// The ambient light comes from every side, and most of it from above.
	float sky = 0.20 * exp(-density * CrownSpan(point, vec3(0.0, 1.0, 0.0) * shrink));
	sky += 0.12 * exp(-density * CrownSpan(point, vec3(0.0, -1.0, 0.0) * shrink));
	sky += 0.17 * exp(-density * CrownSpan(point, vec3(0.94, 0.34, 0.0) * shrink));
	sky += 0.17 * exp(-density * CrownSpan(point, vec3(-0.94, 0.34, 0.0) * shrink));
	sky += 0.17 * exp(-density * CrownSpan(point, vec3(0.0, 0.34, 0.94) * shrink));
	sky += 0.17 * exp(-density * CrownSpan(point, vec3(0.0, 0.34, -0.94) * shrink));
	return vec2(exp(-density * CrownSpan(point, toSun * shrink)), sky);
}

// The ball of `CrownLight` is even, and a crown is not: its leaves stand in clumps with gaps
// between them. How open a point is to the sky was worked out from the leaves themselves when
// the plant grew. The sun finds the open places first, so this moves light from within the
// clumps to their edges.
//
// @param open How open the point is to the sky, as its vertex says.
// @return What to multiply the sun of `CrownLight` by, before it is held to one.
float ClumpSun(float open) {
	return mix(0.12, 1.6, smoothstep(0.2, 0.85, open));
}
