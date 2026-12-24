#version 450
#extension GL_GOOGLE_include_directive : require

// Lights smooth ground where it is drawn, for the pictures that have no G-buffer:
// mirrors, doorways and wormholes. The sun, its near shadow map, the sky and fog.
layout(location = 0) in vec3 inNormal;
layout(location = 1) in vec3 inPlace;
layout(location = 2) in vec4 inPainted[4];

layout(location = 0) out vec4 outColour;

#define TERRAIN_RULES 0
#include "terrain-weights.glsl"
#define TERRAIN_COLOURS 1
#define TERRAIN_MAPS 1
#include "terrain-cover.glsl"
#include "fog.glsl"

layout(set = 2, binding = 0) uniform sampler2D sunMap;
#define CROWN_ROWS_BINDING 3
#include "crown-sky.glsl"

layout(set = 3, binding = 2) uniform Light {
	// Of places relative to the eye the ground was made for.
	mat4 Sun;
	// w: whether there is a sun map.
	vec4 Direction;
	// w: whether the picture is shown as it is, and so tone mapped here.
	vec4 Direct;
	vec4 Ambient;
	vec4 OutdoorAmbient;
	vec4 FogColour;
	// The picture's own eye from that one.
	vec4 Eye;
	// xy: the fog, as `FogShare` reads it. z: one texel of the sun map.
	vec4 Fog;
	// The eye the ground was made for.
	vec4 Origin;
} light;

float SunShare(vec3 normal, vec3 toLight) {
	if (light.Direction.w < 0.5) return 1.0;
	vec4 seen = light.Sun * vec4(inPlace, 1.0);
	vec3 at = seen.xyz / seen.w;
	vec2 uv = vec2(at.x * 0.5 + 0.5, 0.5 - at.y * 0.5);
	if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))) || at.z > 1.0) return 1.0;
	float bias = 0.0015 + 0.0045 * (1.0 - max(dot(normal, toLight), 0.0)), lit = 0.0;
	for (int tap = 0; tap < 4; ++tap) {
		vec2 step = vec2(tap & 1, tap >> 1) - 0.5;
		lit += at.z - bias <= texture(sunMap, uv + step * light.Fog.z).r ? 0.25 : 0.0;
	}
	return lit;
}

void main() {
	TerrainSurface surface = TerrainAt(inPlace, normalize(inNormal), inPainted);
	vec3 normal = surface.Normal;
	vec3 toLight = -normalize(light.Direction.xyz);
	float lambert = max(dot(normal, toLight), 0.0);
	float sky = max(normal.y, 0.0) * CrownSky(inPlace + light.Origin.xyz);
	vec3 lit = surface.Colour *
		((light.Ambient.rgb + light.OutdoorAmbient.rgb * sky) * surface.Openness +
		 light.Direct.rgb * lambert * SunShare(normal, toLight));
	float fog = FogShare(light.Fog.xy, distance(inPlace, light.Eye.xyz));
	lit = mix(lit, light.FogColour.rgb, fog);
	if (light.Direct.w > 0.5) {
		lit = max(lit, vec3(0.0));
		lit = clamp((lit * (2.51 * lit + 0.03)) / (lit * (2.43 * lit + 0.59) + 0.14), 0.0, 1.0);
		lit = pow(lit, vec3(1.0 / 2.2));
	}
	outColour = vec4(lit, 1.0);
}
