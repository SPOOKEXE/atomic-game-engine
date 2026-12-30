// The two axes of a map that lies across the sunlight. `PlanetSunAxes` in `PlanetClouds.cpp` is the same.
#ifndef PLANET_CLOUD_SUN_GLSL
#define PLANET_CLOUD_SUN_GLSL

void PlanetSunAxes(vec3 toSun, out vec3 right, out vec3 over) {
	right = normalize(cross(abs(toSun.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0), toSun));
	over = cross(toSun, right);
}

#endif
