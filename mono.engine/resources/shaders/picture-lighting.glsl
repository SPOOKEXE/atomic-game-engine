// How a surface point is lit in a picture the forward shaders drew, for the passes
// that add to one: plants, impostors, projected decals and mesh particles. The terms are
// those of `surface-shading.glsl`.
//
// Before this, define `shadowImage`, `WEATHER_SHADOW_SAMPLER_BINDING` and
// `CROWN_ROWS_BINDING`. Things that stand past the sun's near map also define
// `PORTAL_BEAM_SAMPLER_BINDING`, which reads the wide ones.

struct WeatherShadowState {
	vec4 Regions[4];
	vec4 Controls;
	vec4 ToSun;
	vec4 Receiver;
};

layout(set = 3, binding = 0) uniform Pass {
	// Clip space to a point relative to the eye.
	mat4 ClipToEye;
	mat4 LightViewProjection;
	// xyz: the eye. w: 1 when the receiver mask holds this picture.
	vec4 Eye;
	// Where the picture is in its image: corner and size in pixels.
	vec4 Area;
	// The sun's direction and light, the two ambient terms, and the fog, as
	// `LightingUniforms` has them.
	vec4 Direction;
	vec4 Direct;
	vec4 Ambient;
	vec4 OutdoorAmbient;
	vec4 FogColour;
	vec4 Fog;
	// x: 1 when there is a sun shadow map. y: one texel of it.
	vec4 Shadow;
	WeatherShadowState CloudShadow;
} pass;

#define WEATHER_SHADOW_INLINE_STATE
#define weatherShadow pass.CloudShadow
#include "weather-shadow-lighting.glsl"
#undef weatherShadow
#include "directional-shadow.glsl"
#ifdef PORTAL_BEAM_SAMPLER_BINDING
#include "portal-shadow-beams.glsl"
#endif
#define MEDIUM_LIGHTS_BINDING 1
#include "medium-lighting.glsl"
#include "fog.glsl"
#include "crown-sky.glsl"
#include "highlight.glsl"

// The forward shader's GGX lobe, without its Fresnel term.
float SunGloss(vec3 normal, vec3 view, vec3 toSun, vec3 halfway, float roughness) {
	float alpha = roughness * roughness * roughness * roughness;
	float peak = max(dot(normal, halfway), 0.0);
	float spread = peak * peak * (alpha - 1.0) + 1.0;
	float mask = (roughness + 1.0) * (roughness + 1.0) * 0.125;
	float facing = max(dot(normal, view), 0.0), lambert = max(dot(normal, toSun), 0.0);
	float shape = alpha / max(3.14159265 * spread * spread, 1e-5);
	// Smith's two terms over the lobe's 4 * facing * lambert.
	return lambert > 0.0 ? shape * 0.25 / ((facing * (1.0 - mask) + mask) * (lambert * (1.0 - mask) + mask)) : 0.0;
}

// How much of the sun the scene's maps let through to a point, clouds apart.
//
// @param normal The surface's without its detail.
float PictureSun(vec3 world, vec3 normal) {
	float lit = DirectionalShadowVisibility(shadowImage, pass.LightViewProjection, pass.Shadow, world, normal);
#ifdef PORTAL_BEAM_SAMPLER_BINDING
	if (pass.Shadow.x > 0.5) lit = SunCascade(lit, (pass.LightViewProjection * vec4(world, 1.0)).xyz, world, normal);
#endif
	return lit;
}

// What the lamps add to a surface, off its matte and its shiny layer.
//
// @param view Towards the eye.
// @param base What the surface reflects head on.
// @param leaves One for a thin leaf, as `LightFromLamp` wants it.
vec3 PictureLamps(
	vec3 world, vec3 normal, vec3 view, vec3 colour, vec3 base, float roughness, float metalness, float leaves
) {
	vec3 lit = vec3(0.0);
	for (int index = 0; index < MAX_LIGHTS; index++) {
		if (index >= int(mediumLights.Count.x)) break;
		vec3 offset = mediumLights.Position[index].xyz - world;
		float away = length(offset);
		LampLight lamp = LightFromLamp(
			normal, view, offset / max(away, 1e-4), away, abs(mediumLights.Colour[index].w),
			mediumLights.Colour[index].rgb * MediumLightFalloff(index, world), colour, base, roughness, metalness, leaves
		);
		lit += lamp.Matte + lamp.Shine;
	}
	return lit;
}

// The light a surface sends to the eye, before fog.
//
// @param ground The surface's normal without its detail, which is what shadows use.
// @param view Towards the eye.
// @param open How much of the light around it reaches it.
// @param shine How strong its reflection is, of a whole one.
vec3 PictureLight(
	vec3 world, vec3 normal, vec3 ground, vec3 view, vec3 colour, float roughness, float metalness, float open, float shine
) {
	vec3 toSun = -normalize(pass.Direction.xyz);
	vec3 base = mix(vec3(0.04), colour, metalness) * shine;
	vec3 halfway = normalize(view + toSun);
	vec3 fresnel = base + (1.0 - base) * pow(clamp(1.0 - max(dot(halfway, view), 0.0), 0.0, 1.0), 5.0);
	vec3 diffuse = colour * (1.0 - fresnel) * (1.0 - metalness);
	float cosine = max(dot(normal, toSun), 0.0);
	vec3 lit = mix(colour, base, metalness) * open *
		(pass.Ambient.rgb + pass.OutdoorAmbient.rgb * (max(normal.y, 0.0) * CrownSky(world)));
	lit += (diffuse * cosine + fresnel * SunGloss(normal, view, toSun, halfway, roughness)) * pass.Direct.rgb *
		PictureSun(world, ground) * WeatherShadowFactor(world);
	return lit + PictureLamps(world, normal, view, colour, base, roughness, metalness, 0.0);
}

// How much of the picture's fog lies in front of something `away` metres off.
float PictureFog(float away) {
	return FogShare(pass.Fog.xy, away);
}
