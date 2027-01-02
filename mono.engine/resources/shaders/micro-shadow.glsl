#ifndef MICRO_SHADOW_GLSL
#define MICRO_SHADOW_GLSL
// How much of the sun gets into the hollows of a surface that its material knows and its
// triangles do not. A place that sees the share `open` of the sky sees it through a cone round its
// normal, and the sun fades where it stands outside. After Danny Chan, "Material Advances in Call
// of Duty: WWII", SIGGRAPH 2018.
//
// @param facing The cosine between the normal and the sun, of either side for a leaf.
float MicroLit(float open, float facing, float strength) {
	float cone = sqrt(max(1.0 - open, 1e-4));
	float lit = min(max(facing, 0.0) / cone, 1.0);
	return mix(1.0, lit * lit, strength);
}
#endif
