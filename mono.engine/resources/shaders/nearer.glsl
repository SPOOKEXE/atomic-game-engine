// Draws something nearer than it is, so that it sorts in front of what it is attached to.

#ifndef NEARER_GLSL
#define NEARER_GLSL

// `world` moved `metres` toward the eye. It goes along its own line of sight, so it keeps its place
// and its size in the picture: moved straight back along the view it would slide out of the middle,
// and stand beside what it belongs to.
//
// @param viewProjection The matrix the picture is drawn with.
// @param forward The unit way into the picture, which all sight of a flat camera has.
vec3 NearerBy(mat4 viewProjection, vec3 eye, vec3 forward, vec3 world, float metres) {
	float depth = (viewProjection * vec4(world, 1.0)).w;
	vec3 grows = vec3(viewProjection[0].w, viewProjection[1].w, viewProjection[2].w);
	if (metres == 0.0) return world;
	if (dot(grows, grows) < 1e-6) return world - forward * metres;
	return world + (eye - world) * (metres / (abs(depth) < 1e-4 ? 1e-4 : depth));
}

#endif
