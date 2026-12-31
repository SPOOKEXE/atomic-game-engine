// Lights ground where it is drawn, for the pictures that have no G-buffer, as
// `deferred-lighting.glsl` lights it in the view: whoever steps through a doorway sees the
// same ground on both sides of the step.
//
// Include after `terrain-cover.glsl`, with TERRAIN_COLOURS 1 and TERRAIN_RULES 0. Its own are the
// blocks and samplers below.
layout(set = 2, binding = 0) uniform sampler2D shadowImage;
#define PORTAL_BEAM_SAMPLER_SET 2
#define PORTAL_BEAM_SAMPLER_BINDING 5
#define PORTAL_BEAM_UNIFORM_SET 3
#define PORTAL_BEAM_UNIFORM_BINDING 3
#define WEATHER_SHADOW_SAMPLER_BINDING 6
#define PICTURE_LIGHT_BINDING 2
#include "picture-lighting.glsl"
#include "micro-shadow.glsl"

// The light of a surface at a place, as it goes into the picture.
vec4 TerrainLit(TerrainSurface surface, vec3 place) {
	vec3 world = place + pass.Ground.xyz, normal = surface.Normal;
	vec3 view = normalize(pass.Eye.xyz - world), toSun = -normalize(pass.Direction.xyz);
	float shade = PictureSun(world, normal);
	if (pass.Ambient.w > 0.0) shade *= MicroLit(surface.Openness, dot(normal, toSun), pass.Ambient.w);
	vec3 arriving = WeatherShadowFactor(world) * SunThroughAir(world);
	float roughness = clamp(surface.Roughness, 0.045, 1.0);
	vec3 lit = PictureLightIn(
		arriving * shade, world, normal, view, surface.Colour, roughness, 0.0, surface.Openness,
		TERRAIN_SPECULAR - TERRAIN_SPECULAR * surface.Dullness
	);
	if (Scatters(surface.Scatter)) {
		vec3 depthRow = vec3(pass.LightViewProjection[0].z, pass.LightViewProjection[1].z, pass.LightViewProjection[2].z);
		float through = surface.Scatter.Bleed <= 0.0 ? 0.0 : pass.Shadow.x < 0.5 ? 1.0 : ScatterThrough(
			surface.Scatter.Bleed,
			SunBuried(shadowImage, (pass.LightViewProjection * vec4(world, 1.0)).xyz, length(depthRow), pass.Shadow.y)
		);
		lit += pass.Direct.rgb * arriving * SunScatterSeen(
			surface.Scatter, normal, view, toSun, surface.Colour, 0.0, roughness, shade, through
		);
	}
	lit = ThroughAir(mix(lit, pass.FogColour.rgb, PictureFog(distance(world, pass.Eye.xyz))), world);
	if (pass.Ground.w > 0.5) {
		lit = max(lit, vec3(0.0));
		lit = clamp((lit * (2.51 * lit + 0.03)) / (lit * (2.43 * lit + 0.59) + 0.14), 0.0, 1.0);
		lit = pow(lit, vec3(1.0 / 2.2));
	}
	return vec4(lit, 1.0);
}
