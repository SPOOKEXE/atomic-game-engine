#version 450
#extension GL_GOOGLE_include_directive : require

// Lights smooth ground where it is drawn, for the pictures that have no G-buffer:
// mirrors, doorways and wormholes. The sun, its near shadow map, the sky and fog.
layout(location = 0) in vec3 inNormal;
layout(location = 1) in vec3 inPlace;
layout(location = 2) in vec4 inPainted0;
layout(location = 3) in vec4 inPainted1;
layout(location = 4) in vec4 inPainted2;
layout(location = 5) in vec4 inPainted3;
layout(location = 6) in float inShore;

layout(location = 0) out vec4 outColour;

#define CROWN_ROWS_BINDING 4
#include "crown-sky.glsl"
#define TERRAIN_RULES 0
#include "terrain-weights.glsl"
#define TERRAIN_COLOURS 1
#define TERRAIN_MAPS 1
#define TERRAIN_RIVERS 5
#include "terrain-cover.glsl"
#include "fog.glsl"
layout(set = 2, binding = 0) uniform sampler2D sunMap;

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
	// xyz: the eye the ground was made for. w: whether crowns shade the light of the sky.
	vec4 Origin;
	// `PlaceRows`.
	vec4 PlaceHead[12];
	vec4 PlaceTable[48];
} light;
#define AIR_HEAD(row) light.PlaceHead[row]
#define AIR_TABLE(row) light.PlaceTable[row]
#include "engine-place.glsl"
#include "engine-air.glsl"
#include "directional-shadow.glsl"

float SunShare(vec3 normal) {
	return DirectionalShadowVisibility(sunMap, light.Sun, vec4(light.Direction.w, light.Fog.z, 0.0, 0.0), inPlace, normal);
}

void main() {
	vec4 painted[4] = vec4[4](inPainted0, inPainted1, inPainted2, inPainted3);
	TerrainSurface surface = TerrainAt(inPlace, normalize(inNormal), painted, inShore);
	vec3 normal = surface.Normal;
	vec3 toLight = -normalize(light.Direction.xyz);
	float lambert = max(dot(normal, toLight), 0.0);
	vec3 world = inPlace + light.Origin.xyz, sun = light.Direct.rgb * SunThroughAir(world);
	float sky = FacesUp(normal, world) * (light.Origin.w > 0.5 ? CrownSky(world) : 1.0);
	vec3 lit = surface.Colour *
		((light.Ambient.rgb + light.OutdoorAmbient.rgb * SkyOverPlace(world) * sky) * surface.Openness +
		 sun * lambert * SunShare(normal));
	if (Scatters(surface.Scatter)) {
		vec3 depthRow = vec3(light.Sun[0].z, light.Sun[1].z, light.Sun[2].z);
		float through = surface.Scatter.Bleed <= 0.0 ? 0.0 : light.Direction.w < 0.5 ? 1.0 : ScatterThrough(
			surface.Scatter.Bleed,
			SunBuried(sunMap, (light.Sun * vec4(inPlace, 1.0)).xyz, length(depthRow), light.Fog.z)
		);
		lit += sun * SunScatterSeen(
			surface.Scatter, normal, normalize(light.Eye.xyz - inPlace), toLight, surface.Colour, 0.0, surface.Roughness,
			SunShare(normal), through
		);
	}
	float fog = FogShare(light.Fog.xy, distance(inPlace, light.Eye.xyz));
	lit = ThroughAir(mix(lit, light.FogColour.rgb, fog), world);
	if (light.Direct.w > 0.5) {
		lit = max(lit, vec3(0.0));
		lit = clamp((lit * (2.51 * lit + 0.03)) / (lit * (2.43 * lit + 0.59) + 0.14), 0.0, 1.0);
		lit = pow(lit, vec3(1.0 / 2.2));
	}
	outColour = vec4(lit, 1.0);
}
