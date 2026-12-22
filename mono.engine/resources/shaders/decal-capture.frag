#version 450
#extension GL_GOOGLE_include_directive : require

// A projected decal in a picture the forward shaders drew: a mirror's, or a face of
// a wormhole's cube. Such a picture holds finished light and no surface images, so
// the painted point is lit here, by the terms of `surface-shading.glsl`, and laid
// over what is there.
//
// The normal comes from the depth around the pixel. What the surface was made of is
// not known, so only a decal's colour and glow show: one that changes nothing but
// the normal, roughness or metalness is not seen in these pictures.

layout(location = 0) flat in uint inRow;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D depthImage;
layout(set = 2, binding = 1) uniform sampler2D receiverMask;
layout(set = 2, binding = 2) uniform sampler2D shadowImage;
#define WEATHER_SHADOW_SAMPLER_BINDING 3
#define DECAL_MAPS_BINDING 4
#define DECAL_ROWS_BINDING 9
#include "decal-paint.glsl"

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

vec3 PointAt(vec2 pixel, float depth) {
	vec2 within = (pixel - pass.Area.xy) / pass.Area.zw;
	vec4 at = pass.ClipToEye * vec4(within.x * 2.0 - 1.0, 1.0 - within.y * 2.0, depth, 1.0);
	return at.xyz / at.w;
}

// The step from `point` to the surface a pixel to one side, taken on the side that
// lies closer, so an edge does not bend the normal beside it.
vec3 StepAlong(ivec2 texel, ivec2 side, vec3 point) {
	ivec2 low = ivec2(pass.Area.xy), high = ivec2(pass.Area.xy + pass.Area.zw) - 1;
	ivec2 after = min(texel + side, high), before = max(texel - side, low);
	vec3 forward = PointAt(vec2(after) + 0.5, texelFetch(depthImage, after, 0).r) - point;
	vec3 back = point - PointAt(vec2(before) + 0.5, texelFetch(depthImage, before, 0).r);
	if (after == texel) return back;
	if (before == texel) return forward;
	return dot(forward, forward) < dot(back, back) ? forward : back;
}

void main() {
	DecalRow row = decals.rows[inRow];
	ivec2 texel = ivec2(gl_FragCoord.xy);
	float depth = texelFetch(depthImage, texel, 0).r;
	if (depth >= 1.0) discard;
	vec3 point = PointAt(gl_FragCoord.xy, depth);
	vec3 local = DecalLocal(row, point, pass.Eye.xyz);
	if (!DecalReaches(local)) discard;
	if (pass.Eye.w > 0.5 && !DecalTakes(row, uint(texelFetch(receiverMask, texel, 0).r * 255.0 + 0.5)))
		discard;

	vec3 across = cross(StepAlong(texel, ivec2(1, 0), point), StepAlong(texel, ivec2(0, 1), point));
	float size = length(across);
	if (size <= 0.0) discard;
	// Towards the eye, whichever way round the picture is.
	vec3 surface = across * (dot(across, point) > 0.0 ? -1.0 : 1.0) / size;
	float away = length(point);
	vec3 rightward = normalize(PointAt(gl_FragCoord.xy + vec2(1.0, 0.0), depth));
	vec3 downward = normalize(PointAt(gl_FragCoord.xy + vec2(0.0, 1.0), depth));
	vec3 stepX = OnPlane(vec3(0.0), rightward, point, surface, away) - point;
	vec3 stepY = OnPlane(vec3(0.0), downward, point, surface, away) - point;
	DecalPaint paint;
	if (!PaintDecal(row, local, surface, stepX, stepY, paint)) discard;

	vec3 world = point + pass.Eye.xyz;
	vec3 normal = normalize(mix(surface, paint.Normal, paint.Opacity * row.Surface.z));
	// The forward shader's own values for a surface that names none.
	float roughness = mix(0.65, paint.Roughness, row.Emission.w);
	float metalness = mix(0.0, paint.Metalness, row.Emission.w);
	vec3 view = -point / away;
	vec3 toSun = -normalize(pass.Direction.xyz);
	vec3 base = mix(vec3(0.04), paint.Colour, metalness);
	vec3 halfway = normalize(view + toSun);
	vec3 fresnel = base + (1.0 - base) * pow(clamp(1.0 - max(dot(halfway, view), 0.0), 0.0, 1.0), 5.0);
	vec3 diffuse = paint.Colour * (1.0 - fresnel) * (1.0 - metalness);
	float cosine = max(dot(normal, toSun), 0.0);
	vec3 lit = mix(paint.Colour, base, metalness) *
		(pass.Ambient.rgb + pass.OutdoorAmbient.rgb * max(normal.y, 0.0));
	lit += (diffuse * cosine + fresnel * SunGloss(normal, view, toSun, halfway, roughness)) * pass.Direct.rgb *
		DirectionalShadowVisibility(shadowImage, pass.LightViewProjection, pass.Shadow, world, normal, toSun) *
		WeatherShadowFactor(world);
	for (int index = 0; index < MAX_LIGHTS; index++) {
		if (index >= int(mediumLights.Count.x)) break;
		vec3 toLight = normalize(mediumLights.Position[index].xyz - world);
		lit += diffuse * mediumLights.Colour[index].rgb * max(dot(normal, toLight), 0.0) *
			MediumLightFalloff(index, world);
	}

	float fog = clamp((away - pass.Fog.x) / max(pass.Fog.y - pass.Fog.x, 0.0001), 0.0, 1.0);
	float cover = paint.Opacity * row.Colour.w;
	outColour = vec4(
		mix(lit, pass.FogColour.rgb, fog) * cover + paint.Emission * (paint.Opacity * (1.0 - fog)), cover
	);
}
