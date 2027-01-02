// What the eye sees along a way in a world with round bodies: the air, and past it the sun, the stars
// and the picture of space. `planet-sky.frag`, `capture-planet-sky.frag` and `planet-environment.comp`
// lay it out.
#ifndef PLANET_AIR_GLSL
#define PLANET_AIR_GLSL

#include "engine-air.glsl"

// Steps of `Atmosphere`'s `Samples`, or none to take where there is no air.
int AirSteps() {
	return AirIsThere() ? int(AIR_HAZE_TAKES.w) : 0;
}

AirBetween AirBeforeEye(vec3 way) {
	return AirMarch(PLACE_BODY.xyz, PLACE_EYE.w, way, AIR_ENDLESS, AirSteps());
}
// Before what is drawn `at` metres from the eye.
AirBetween AirBeforePlace(vec3 at) {
	vec3 world = PLACE_EYE.xyz + at;
	return AirTo(PLACE_BODY.xyz, PLACE_EYE.w, at, PlaceAltitude(world), PlaceUp(world), AirSteps());
}

// Ground that is not drawn, as light toward the eye for one of sunlight.
vec3 BareGround(vec3 way, float far) {
	vec3 at = PLACE_EYE.xyz + way * far;
	return AIR_GROUND.rgb * (SunThroughAir(at) * max(dot(PlaceUp(at), AIR_SUN.xyz), 0.0) + SkyOverPlace(at) * AIR_NOON);
}

// The sun through air that leaves `through` of it, for one of sunlight. As bright as it is it would be
// a white hole in the bloom, so it is some thirty times a white wall.
vec3 SunDisc(vec3 way, float pixelAngle, vec3 through) {
	float from = length(way - AIR_SUN.xyz) / AIR_OZONE.w;
	if (from > 1.0 + 2.0 * pixelAngle / AIR_OZONE.w) return vec3(0.0);
	// Darker towards its edge, and there redder.
	float middle = sqrt(max(1.0 - from * from, 0.0));
	vec3 edge = pow(vec3(max(middle, 0.05)), vec3(0.42, 0.50, 0.65));
	// So bright a red would still be shown as white, and the eye sees a red sun: its tint counts more.
	vec3 tint = through / max(max(through.r, max(through.g, through.b)), 1e-6);
	return 10.0 * edge * through * tint * tint * clamp((1.0 - from) * AIR_OZONE.w / pixelAngle + 0.5, 0.0, 1.0);
}

#endif
