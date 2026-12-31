// The colour of river water by the earth it carries, `water::RiverSiltOf`, for the water itself and for
// the paint that stands for it far off.
#ifndef RIVER_SILT_GLSL
#define RIVER_SILT_GLSL

// Green-brown where there is some and brown where there is much.
const vec3 SILT_SOME = vec3(0.055, 0.072, 0.034), SILT_MUCH = vec3(0.115, 0.095, 0.052);
// What a metre of the brownest water takes of light besides, blue first.
const vec3 SILT_TAKES = vec3(0.25, 0.45, 1.1);

// The light it sends back.
vec3 SiltColour(vec3 clear, float silt) {
	return mix(mix(clear, SILT_SOME, smoothstep(0.0, 0.4, silt)), SILT_MUCH, smoothstep(0.4, 1.0, silt));
}

// How much a river keeps of how dense clear water is, for one without earth lets see far.
float SiltClears(float silt) {
	return mix(0.4, 1.0, smoothstep(0.0, 0.3, silt));
}

// How dense it is a metre, from what it is without.
float SiltDensity(float clear, float silt) {
	return clear * SiltClears(silt) + silt * (0.35 + 2.4 * silt);
}

#endif
