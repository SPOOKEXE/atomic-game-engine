// The one place small-scale water normals come from.
//
// `WaterMicroNormal` is called once per water pixel by `water-surface.frag`,
// after the waves and before any light is worked out. Physics never sees what it
// adds. Anything finer than a wave (wind ripples, rain rings, a texture) goes
// here and nowhere else.

#ifndef WATER_MICRO_NORMAL_GLSL
#define WATER_MICRO_NORMAL_GLSL

#include "rain-common.glsl"

// The surface normal with ripples too small to be waves.
//
// place      World position of the pixel.
// normal     Unit normal of the waves there.
// flow       Metres a second the water carries its surface, over X and Z.
// wind       Metres a second at 10 m, over X and Z.
// rain       Rain landing here, over 10 mm/h.
// seconds    The water clock, wrapped at 1024.
// footprint  Metres one pixel covers. Ripples it cannot show are left out.
// strength   `WaterAppearance::Ripples`, 0 to 2.
vec3 WaterMicroNormal(
	vec3 place, vec3 normal, vec2 flow, vec2 wind, float rain, float seconds, float footprint, float strength
) {
	float speed = length(wind);
	// Still air leaves a mirror; a breeze is already as rough as this gets.
	float height = strength * clamp(0.15 + speed * 0.12, 0.0, 1.0);
	float heading = speed > 0.01 ? atan(wind.y, wind.x) : 0.0;
	vec2 slope = vec2(0.0);
	float metres = 1.7;
	for (int index = 0; index < 6; index++) {
		float turn = heading + (float(index & 1) * 2.0 - 1.0) * (0.35 + 0.21 * float(index));
		vec2 direction = vec2(cos(turn), sin(turn));
		float waveNumber = 6.2831853 / metres;
		// Whole turns in 1024 s, so the wrapped clock never shows.
		float rate = round(sqrt(9.81 * waveNumber) * 162.97466) / 162.97466;
		// The current carries ripples with it, in two layers that swap places.
		float seen = clamp(metres / max(footprint, 1e-4) * 0.5 - 1.0, 0.0, 1.0);
		for (int layer = 0; layer < 2; layer++) {
			float age = fract(seconds * 0.25 + 0.5 * float(layer));
			vec2 carried = place.xz - flow * (age - 0.5) * 4.0;
			float weight = 1.0 - abs(2.0 * age - 1.0);
			float angle = dot(direction, carried) * waveNumber - rate * seconds + float(index * 7 + layer * 3);
			slope += direction * cos(angle) * 0.022 * seen * weight;
		}
		metres *= 0.62;
	}
	slope *= height;
	// A ring on open water runs wider and steeper than one on a wet road, and is
	// still gone some metres off, where the caller roughens the surface instead.
	const float RING_SPREAD = 1.9, RING_SLOPE = 2.2;
	float rings = strength * clamp(0.03 * RING_SPREAD / max(footprint, 1e-4) - 1.0, 0.0, 1.0);
	if (rain > 0.0 && rings > 0.0) {
		vec3 ripples = RainRipples(place.xz / RING_SPREAD, min(rain, 1.0), seconds);
		slope -= ripples.xy / max(ripples.z, 0.1) * min(rings, 1.0) * RING_SLOPE;
	}
	return normalize(normal + vec3(-slope.x, 0.0, -slope.y));
}

#endif
