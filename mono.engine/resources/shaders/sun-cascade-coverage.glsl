#ifndef SUN_CASCADE_COVERAGE_GLSL
#define SUN_CASCADE_COVERAGE_GLSL
// How much of a receiver the near sun cascade answers for.
//
// The near map covers a cube around the eye. A receiver near its edge blends
// toward the far cascade over a band this wide, in the near map's 0..1
// coordinates, so the switch between the two leaves no visible line.
#define SUN_CASCADE_BAND 0.08

// @param projected The receiver in the near map's clip space (xy -1..1, z 0..1).
// @return 1 well inside the near map, 0 outside it, a ramp across the band.
float SunNearCoverage(vec3 projected) {
	vec3 inside = vec3(projected.xy * 0.5 + 0.5, projected.z);
	vec3 edge = min(inside, 1.0 - inside);
	return clamp(min(edge.x, min(edge.y, edge.z)) / SUN_CASCADE_BAND, 0.0, 1.0);
}
#endif
