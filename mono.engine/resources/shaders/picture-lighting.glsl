// How a surface point is lit in a picture the forward shaders drew, for the passes
// that add to one: projected decals and mesh particles. The terms are those of
// `surface-shading.glsl`.
//
// Before this, define `shadowImage`, `WEATHER_SHADOW_SAMPLER_BINDING` and
// `CROWN_ROWS_BINDING`.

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
#define MEDIUM_LIGHTS_BINDING 1
#include "medium-lighting.glsl"
#include "fog.glsl"
#include "crown-sky.glsl"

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


// The light a surface sends to the eye, before fog.
//
// @param ground The surface's normal without its detail, which is what shadows use.
// @param view Towards the eye.
vec3 PictureLight(
	vec3 world, vec3 normal, vec3 ground, vec3 view, vec3 colour, float roughness, float metalness
) {
	vec3 toSun = -normalize(pass.Direction.xyz);
	vec3 base = mix(vec3(0.04), colour, metalness);
	vec3 halfway = normalize(view + toSun);
	vec3 fresnel = base + (1.0 - base) * pow(clamp(1.0 - max(dot(halfway, view), 0.0), 0.0, 1.0), 5.0);
	vec3 diffuse = colour * (1.0 - fresnel) * (1.0 - metalness);
	float cosine = max(dot(normal, toSun), 0.0);
	vec3 lit = mix(colour, base, metalness) *
		(pass.Ambient.rgb + pass.OutdoorAmbient.rgb * (max(normal.y, 0.0) * CrownSky(world)));
	lit += (diffuse * cosine + fresnel * SunGloss(normal, view, toSun, halfway, roughness)) * pass.Direct.rgb *
		DirectionalShadowVisibility(shadowImage, pass.LightViewProjection, pass.Shadow, world, ground, toSun) *
		WeatherShadowFactor(world);
	for (int index = 0; index < MAX_LIGHTS; index++) {
		if (index >= int(mediumLights.Count.x)) break;
		vec3 toLight = normalize(mediumLights.Position[index].xyz - world);
		lit += diffuse * mediumLights.Colour[index].rgb * max(dot(normal, toLight), 0.0) *
			MediumLightFalloff(index, world);
	}
	return lit;
}

// How much of the picture's fog lies in front of something `away` metres off.
float PictureFog(float away) {
	return FogShare(pass.Fog.xy, away);
}
