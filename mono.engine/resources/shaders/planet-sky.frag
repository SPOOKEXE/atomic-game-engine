#version 450
#extension GL_GOOGLE_include_directive : require

// `sky.frag` for a world with round bodies: the sky behind the view, and the air before all that is
// drawn, from the ground to space.

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D litImage;
layout(set = 2, binding = 1) uniform sampler2D depthImage;
// What lies past the air.
layout(set = 2, binding = 2) uniform sampler2D spaceImage;

#define PLACE_SET 3
#define PLACE_BINDING 1
#include "engine-place-rows.glsl"
#include "projection.glsl"
#define AIR_CLOUDED
#include "planet-sky.glsl"
layout(set = 3, binding = 2) uniform WeatherShadowLighting {
	vec4 Regions[4];
	vec4 Controls;
	vec4 ToSun;
	vec4 Receiver;
} weatherShadow;
#define WEATHER_SHADOW_INLINE_STATE
#define WEATHER_SHADOW_SAMPLER_BINDING 3
#include "weather-shadow-lighting.glsl"
#include "planet-cloud-air.glsl"

void main() {
	vec4 lit = texture(litImage, inUv);
	float depth = texture(depthImage, inUv * pass.Target.zw).r;
	float behind = NothingDrawn(depth) ? 1.0 : 0.0;
	if (behind > 0.5 && pass.Fog.w > 1.5) {
		outColour = vec4(0.0);
		return;
	}
	vec3 colour = vec3(0.0);
	if (behind < 0.5) {
		vec4 seen = pass.ClipToScene * vec4(inUv.x * 2.0 - 1.0, 1.0 - inUv.y * 2.0, depth, 1.0);
		vec3 at = seen.xyz / seen.w;
		float far = length(at);
		if (pass.Fog.y > 0.0) behind = smoothstep(pass.Fog.x, pass.Fog.y, far);
		AirBetween air = AirBeforePlace(at);
		colour = lit.rgb * air.Through + air.Light * AIR_LIGHT.rgb;
	}
	if (behind > 0.0) colour = mix(colour, PlanetSkyColour(spaceImage, inUv), behind);
	outColour = vec4(colour, lit.a);
}
