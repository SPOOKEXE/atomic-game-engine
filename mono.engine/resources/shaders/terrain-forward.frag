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

#define CROWN_ROWS_BINDING 5
#include "crown-sky.glsl"
#define TERRAIN_RULES 0
#define TERRAIN_CLIMATES 4
#include "terrain-weights.glsl"
#define TERRAIN_COLOURS 1
#define TERRAIN_MAPS 1
#define TERRAIN_RIVERS 6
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
} groundLight;
#define AIR_HEAD(row) groundLight.PlaceHead[row]
#define AIR_TABLE(row) groundLight.PlaceTable[row]
#include "engine-place.glsl"
#include "engine-air.glsl"
#include "directional-shadow.glsl"

float SunShare(vec3 normal) {
	return DirectionalShadowVisibility(sunMap, groundLight.Sun, vec4(groundLight.Direction.w, groundLight.Fog.z, 0.0, 0.0), inPlace, normal);
}

void main() {
	vec4 painted[4] = vec4[4](inPainted0, inPainted1, inPainted2, inPainted3);
	TerrainSurface surface = TerrainAt(
		inPlace, TerrainRelief(inPlace, normalize(inNormal), dFdx(inPlace), dFdy(inPlace)), painted, inShore
	);
	vec3 normal = surface.Normal;
	vec3 toLight = -normalize(groundLight.Direction.xyz);
	float lambert = max(dot(normal, toLight), 0.0);
	vec3 world = inPlace + groundLight.Origin.xyz, sun = groundLight.Direct.rgb * SunThroughAir(world);
	float sky = FacesUp(normal, world) * (groundLight.Origin.w > 0.5 ? CrownSky(world) : 1.0);
	vec3 lit = surface.Colour *
		((groundLight.Ambient.rgb + groundLight.OutdoorAmbient.rgb * SkyOverPlace(world) * sky) * surface.Openness +
		 sun * lambert * SunShare(normal));
	if (Scatters(surface.Scatter)) {
		vec3 depthRow = vec3(groundLight.Sun[0].z, groundLight.Sun[1].z, groundLight.Sun[2].z);
		float through = surface.Scatter.Bleed <= 0.0 ? 0.0 : groundLight.Direction.w < 0.5 ? 1.0 : ScatterThrough(
			surface.Scatter.Bleed,
			SunBuried(sunMap, (groundLight.Sun * vec4(inPlace, 1.0)).xyz, length(depthRow), groundLight.Fog.z)
		);
		lit += sun * SunScatterSeen(
			surface.Scatter, normal, normalize(groundLight.Eye.xyz - inPlace), toLight, surface.Colour, 0.0, surface.Roughness,
			SunShare(normal), through
		);
	}
	float fog = FogShare(groundLight.Fog.xy, distance(inPlace, groundLight.Eye.xyz));
	lit = ThroughAir(mix(lit, groundLight.FogColour.rgb, fog), world);
	if (groundLight.Direct.w > 0.5) {
		lit = max(lit, vec3(0.0));
		lit = clamp((lit * (2.51 * lit + 0.03)) / (lit * (2.43 * lit + 0.59) + 0.14), 0.0, 1.0);
		lit = pow(lit, vec3(1.0 / 2.2));
	}
	outColour = vec4(lit, 1.0);
}
