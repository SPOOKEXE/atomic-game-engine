// How a surface point is lit in a picture the forward shaders drew, for the passes
// that add to one: plants, impostors, projected decals and mesh particles. The terms are
// those of `surface-shading.glsl`.
//
// Before this, define `shadowImage`, `WEATHER_SHADOW_SAMPLER_BINDING` and
// `CROWN_ROWS_BINDING`. Things that stand past the sun's near map also define
// `PORTAL_BEAM_SAMPLER_BINDING`, which reads the wide ones.
//
// The ground has two blocks of its own and a stage no more than four. So it defines
// PICTURE_LIGHT_BINDING, one block with the light and the lamps in it, `PictureGroundUniforms`.

struct WeatherShadowState {
	vec4 Regions[4];
	vec4 Controls;
	vec4 ToSun;
	vec4 Receiver;
};

#ifdef PICTURE_LIGHT_BINDING
struct PictureLampRows {
	vec4 Position[16];
	vec4 Colour[16];
	vec4 Direction[16];
	vec4 Count;
};
#define mediumLights pass.Lamps
#else
#define PICTURE_LIGHT_BINDING 0
#endif

layout(set = 3, binding = PICTURE_LIGHT_BINDING) uniform Pass {
	// Clip space to a point relative to the eye.
	mat4 ClipToEye;
	mat4 LightViewProjection;
	// xyz: the eye. w: 1 when the receiver mask holds this picture.
	vec4 Eye;
	// Where the picture is in its image: corner and size in pixels.
	vec4 Area;
	// The sun's direction and light, the two ambient terms, and the fog, as
	// `LightingUniforms` has them. `Ambient.w` is `Lighting.MicroShadows`.
	vec4 Direction;
	vec4 Direct;
	vec4 Ambient;
	vec4 OutdoorAmbient;
	vec4 FogColour;
	vec4 Fog;
	// x: 1 when there is a sun shadow map. y: one texel of it.
	vec4 Shadow;
	WeatherShadowState CloudShadow;
	// `PlaceRows`.
	vec4 PlaceHead[12];
	vec4 PlaceTable[48];
#ifdef mediumLights
	PictureLampRows Lamps;
	// xyz: the eye the ground was made for, which its places are from. w: whether the picture is
	// shown as it is, and so tone mapped by who draws into it.
	vec4 Ground;
#endif
} pass;
#define AIR_HEAD(row) pass.PlaceHead[row]
#define AIR_TABLE(row) pass.PlaceTable[row]
#include "engine-place.glsl"
#include "engine-air.glsl"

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
#include "micro-shadow.glsl"

// How much of the sun gets into the hollows of a surface its material knows.
//
// @param open How much of the light around it reaches it.
float PictureHollows(vec3 normal, float open) {
	return pass.Ambient.w > 0.0 ? MicroLit(open, abs(dot(normal, normalize(pass.Direction.xyz))), pass.Ambient.w) : 1.0;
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

// What the sun and the lamps send out from a surface to the eye, and the light all around it, before
// fog.
//
// @param sunlit How much of the sun reaches it, of each colour.
// @param view Towards the eye.
// @param open How much of the light around it reaches it.
// @param shine How strong its reflection is, of a whole one.
vec3 PictureLightIn(
	vec3 sunlit, vec3 world, vec3 normal, vec3 view, vec3 colour, float roughness, float metalness, float open, float shine
) {
	vec3 toSun = -normalize(pass.Direction.xyz);
	vec3 base = mix(vec3(0.04), colour, metalness) * shine;
	vec3 halfway = normalize(view + toSun);
	vec3 fresnel = FresnelSchlick(max(dot(halfway, view), 0.0), base);
	vec3 diffuse = colour * (1.0 - fresnel) * (1.0 - metalness);
	float cosine = max(dot(normal, toSun), 0.0);
	vec3 lit = mix(colour, base, metalness) * open *
		(pass.Ambient.rgb + LightAround(normal, world, pass.OutdoorAmbient.rgb, pass.Direct.rgb * SunThroughAir(world)) * CrownSky(world));
	lit += (diffuse * cosine * pass.Direct.rgb + fresnel * SunHighlight(normal, view, toSun, roughness, pass.Direct.rgb)) * sunlit;
	return lit + PictureLamps(world, normal, view, colour, base, roughness, metalness, 0.0);
}

// The same with the shade of the scene, of the clouds and of its own hollows.
//
// @param ground The surface's normal without its detail, which is what shadows use.
vec3 PictureLight(
	vec3 world, vec3 normal, vec3 ground, vec3 view, vec3 colour, float roughness, float metalness, float open, float shine
) {
	vec3 sunlit =
		PictureSun(world, ground) * PictureHollows(normal, open) * WeatherShadowFactor(world) * SunThroughAir(world);
	return PictureLightIn(sunlit, world, normal, view, colour, roughness, metalness, open, shine);
}

// What a picture that is shown as it is makes of the light in it.
vec3 PictureToned(vec3 lit) {
	lit = max(lit, vec3(0.0));
	lit = clamp((lit * (2.51 * lit + 0.03)) / (lit * (2.43 * lit + 0.59) + 0.14), 0.0, 1.0);
	return pow(lit, vec3(1.0 / 2.2));
}

// How much of the picture's fog lies in front of something `away` metres off.
float PictureFog(float away) {
	return FogShare(pass.Fog.xy, away);
}
