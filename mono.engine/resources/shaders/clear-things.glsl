#ifndef CLEAR_THINGS_GLSL
#define CLEAR_THINGS_GLSL

// What a metre of clear stuff takes of light, in nepers, where `thickness` metres leave `colour`.
vec3 MetreTakes(vec3 colour, float thickness) {
	return -log(clamp(colour, vec3(1e-4), vec3(1.0))) / max(thickness, 1e-4);
}

#endif
