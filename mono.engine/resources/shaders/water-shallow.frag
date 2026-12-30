#version 450
#extension GL_GOOGLE_include_directive : require

// Still water on flat ground that a trough of the waves lies under: `water-level.glsl` says
// where. Drawn over the lit scene before the surface, which takes over where it stands higher
// than the ground does.

#include "projection.glsl"
#include "water-common.glsl"
#include "water-micro-normal.glsl"

layout(location = 0) flat in int inPiece;
// Light to add, and in alpha the share of the picture that stays.
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D sceneDepth;
layout(set = 2, binding = 1) uniform sampler2D environmentImage;
layout(set = 2, binding = 2) uniform sampler2D shadowImage;
layout(set = 2, binding = 3) uniform sampler2DArray shoreNow;
layout(set = 2, binding = 4) uniform sampler2DArray shoreLast;

layout(set = 3, binding = 0) uniform View {
	WaterView Row;
} view;
layout(set = 3, binding = 1) uniform Body {
	WaterBodyRow Row;
} body;
layout(set = 3, binding = 2) uniform Waves {
	WaterWaveRow Row[WATER_MAXIMUM_WAVES];
} waves;
layout(set = 3, binding = 3) uniform Wakes {
	WaterWake Row[WATER_MAXIMUM_WAKES];
} wakes;

#include "water-lighting.glsl"
#include "water-level.glsl"

// Metres of water over which it begins, as at the edge of the surface.
const float FILM = 0.04;

void main() {
	vec2 uv = gl_FragCoord.xy * view.Row.Screen.xy;
	float axial = textureLod(sceneDepth, uv, 0.0).r;
	vec3 world = WorldAtLinearDepth(
		view.Row.InverseViewProjection, view.Row.CameraDepth, LensMiddle(view.Row.ViewProjection), uv, axial
	);
	vec3 toEye = view.Row.Eye.xyz - world;
	vec3 facing = cross(dFdx(world), dFdy(world));
	facing /= max(length(facing), 1e-12) * (dot(facing, toEye) < 0.0 ? -1.0 : 1.0);
	float deepest = body.Row.Wind.z, still = body.Row.Place.y - world.y;
	if (axial >= view.Row.Screen.z * 0.99 || abs(still) > deepest || toEye.y <= 0.0) discard;
	int kind = int(body.Row.Extent.w);
	float edge = kind == WATER_OCEAN ? 1e9 : WaterEdge(body.Row, WaterToLocal(body.Row, world.xz));
	if (edge <= 0.0) discard;
	float share = kind == WATER_OCEAN ? 1.0 : WaterShoreFade(edge, body.Row.Extent.z);
	float levels = WaterLevels(world.xz, facing, still, share);
	float depth = still + WaterLap(world.xz);
	float shown = levels * smoothstep(0.0, FILM, depth);
	if (shown <= 0.004) discard;

	float distance_ = length(toEye);
	vec3 eye = toEye / max(distance_, 1e-4);
	float footprint = WaterFootprint(distance_, eye);
	WaterShoreSurface over = WaterWavesOver(world.xz, share, WaterGrain(distance_, eye, footprint), 0.0);
	shown *= 1.0 - WaterTakesOver(over.Wave.Offset.y + still);
	if (shown <= 0.004) discard;

	// It mirrors the sky as the waves beside it do.
	vec3 lies = normalize(over.Wave.Normal);
	float ripples;
	vec3 normal = WaterMicroNormal(world, lies, body.Row.Flow.xz, vec3(0.0), body.Row.Wind.xy, view.Row.Images.y,
		view.Row.Eye.w, WaterRippleFootprint(distance_, eye), body.Row.Look.z, ripples);
	vec3 toSun = -normalize(view.Row.Sun.xyz);
	vec3 sunlight = WaterSunlight(world, toSun);
	float stirred = WaterStirred(footprint), lit = max(dot(normal, eye), 0.03);
	float spread = clamp(0.03 + 0.25 * body.Row.Look.y + 0.05 * sqrt(footprint) + 0.06 * stirred, 0.0, 0.18);
	float fresnel = WaterFresnel(lit, min(sqrt(spread * spread + 0.5 * ripples * ripples), 0.3));
	float thickness = WaterSightLength(depth, lit);
	float scattered = 1.0 - exp(-body.Row.Colour.a * thickness);
	vec3 passed = WaterPassed(thickness, depth, toSun, WaterSunShare(sunlight, dot(facing, toSun)), vec3(1.0)) * (1.0 - scattered) * (1.0 - fresnel);
	vec3 mirror = reflect(-eye, normal);
	vec3 light = WaterWithin(sunlight, toSun) * scattered * (1.0 - fresnel) +
				 SkyMirrored(normalize(vec3(mirror.x, max(abs(mirror.y), 0.004), mirror.z)), toSun, WaterShade(sunlight)) *
					 fresnel +
				 sunlight * SunGlitter(normal, eye, toSun, lit,
								WaterRoughness(0.0, footprint, stirred, ripples * ripples));
	vec4 foam = WaterFoam(world, 0.0, vec4(body.Row.Flow.xyz, 0.0), vec4(0.0), WaterSheet(0.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0),
		lies, over, vec3(0.0), footprint, depth, 0.0, sunlight, toSun);
	float haze = WaterHaze(distance_);
	light = mix(light, foam.rgb, foam.a) * (1.0 - haze);
	// The picture under it has the fog of its way already.
	float stays = dot(passed, vec3(1.0 / 3.0)) * (1.0 - foam.a);
	light += view.Row.FogColour.rgb * (1.0 - stays) * haze;
	outColour = vec4(light * shown, mix(1.0, stays, shown));
}
