// Shared shading for native colour and optional unrounded capture responses.
#include "projection.glsl"
#include "contact-shadow.glsl"
#include "ambient-lighting.glsl"
#include "surface-planes.glsl"
#include "fog.glsl"
// The deferred set's weather sampler follows the portal beam sampler.
#define WEATHER_SHADOW_SAMPLER_BINDING 8
#include "weather-shadow-lighting.glsl"

layout(location = 0) in vec2 inUv;

layout(set = 2, binding = 0) uniform sampler2D albedoImage;
layout(set = 2, binding = 1) uniform sampler2D normalImage;
layout(set = 2, binding = 2) uniform sampler2D materialImage;
layout(set = 2, binding = 3) uniform sampler2D emissiveImage;
layout(set = 2, binding = 4) uniform sampler2D depthImage;
layout(set = 2, binding = 5) uniform sampler2D occlusionImage;
layout(set = 2, binding = 6) uniform sampler2D shadowImage;

// `ray-resolve.comp`'s results. The last channel of each is how much it counts for against the
// rasteriser's own answer.
#ifdef RAY_LIGHTING
layout(set = 2, binding = 9) uniform sampler2D rayVisibilityImage;
layout(set = 2, binding = 10) uniform sampler2D rayBounceImage;
layout(set = 2, binding = 11) uniform sampler2D rayReflectionImage;
#include "environment-brdf.glsl"
#include "plant-shadow.glsl"
#else
// The crowns from above. Rays find the light of the sky themselves.
layout(set = 2, binding = 9) uniform sampler2D crownImage;
// The colour clear things give the sun. Rays find that too.
layout(set = 2, binding = 10) uniform sampler2D sunTintImage;
#include "sun-tint.glsl"
#endif

#define PORTAL_BEAM_SAMPLER_BINDING 7
#include "portal-shadow-beams.glsl"
#include "engine-place.glsl"
#include "engine-air.glsl"

layout(set = 3, binding = 0) uniform Pass {
	mat4 InverseViewProjection;
	mat4 LightViewProjection;
	// w: the `quantum` of `DepthSlack`.
	vec4 Planes;
	vec4 Target;
	vec4 Direction;
	// w: `Lighting.MicroShadows`.
	vec4 Ambient;
	// w: the height of the sea, or far below everything.
	vec4 OutdoorAmbient;
	// w: how many metres `ContactLit` looks towards the sun, or 0.
	vec4 Direct;
	vec4 Eye;
	vec4 CameraDepth;
	vec4 FogColour;
	// x: fog start. y: fog end.
	vec4 Fog;
	// x: shadow map present. y: one shadow texel. w: how far off it shows plants, or 0.
	vec4 Shadow;
	// The window of `CrownSky`. z: 0 when no crown shades this view.
	vec4 Crowns;
	// `Volumes` to `GlowCells` of `PbrUniforms`.
	vec4 Unused[134];
	// `QuietWater`: the place and then the axes of each.
	vec4 Quiet[16];
}
pass;

#ifndef RAY_LIGHTING
#define CROWN_IMAGE crownImage
#define CROWN_WINDOW pass.Crowns
#include "crown-sky.glsl"
#endif

layout(set = 3, binding = 1) uniform Lights {
	vec4 Position[MAX_LIGHTS];
	vec4 Colour[MAX_LIGHTS];
	vec4 Direction[MAX_LIGHTS];
	vec4 Count;
}
lights;

#include "highlight.glsl"
#include "light-scatter.glsl"

vec3 WorldAt(vec2 uv, float distance) {
	return WorldAtLinearDepth(pass.InverseViewProjection, pass.CameraDepth, pass.Fog.zw, uv, distance);
}

#include "directional-shadow.glsl"

float ShadowFactor(vec3 world, vec3 normal) {
    float nearVisibility =
        DirectionalShadowVisibility(shadowImage, pass.LightViewProjection, pass.Shadow, world, normal);
    if (pass.Shadow.x < 0.5) {
        return nearVisibility;
    }
    vec4 lightPosition = pass.LightViewProjection * vec4(world, 1.0);
    vec3 nearProjected = lightPosition.xyz / max(lightPosition.w, 1e-6);
    return SunCascade(nearVisibility, nearProjected, world, normal);
}

// In water grains lose their flash: it bends light almost as much as they do.
bool InQuietWater(vec3 world) {
	if (PlaceAltitude(world) < pass.OutdoorAmbient.w) return true;
	for (int body = 0; body < 16 && pass.Quiet[body].w != 0.0; body += 2) {
		vec4 place = pass.Quiet[body], axes = pass.Quiet[body + 1];
		vec3 off = world - place.xyz;
		if (off.y > 0.0 || off.y < -abs(place.w)) continue;
		vec2 within = abs(vec2(dot(off.xz, axes.xy), dot(off.xz, axes.zw)));
		if (place.w < 0.0 ? dot(within, within) < 1.0 : max(within.x, within.y) < 1.0) return true;
	}
	return false;
}

// What the surface at a pixel scatters. Only an ordinary material's emissive alpha says so.
SurfaceScatter ScatterAt(vec2 geometryUv, vec4 packed, vec3 world) {
	if (packed.a < 0.85) return SCATTER_NONE;
	SurfaceScatter scatter =
		UnpackScatter(texelFetch(emissiveImage, ivec2(geometryUv * vec2(textureSize(emissiveImage, 0))), 0).a);
	if (scatter.Spark > 0.0 && InQuietWater(world)) scatter.Spark = 0.0;
	return scatter;
}

// How much of the sun comes through what the shadow map says a place lies under.
float SunThrough(vec3 world, float bleed) {
	if (pass.Shadow.x < 0.5) return 1.0;
	vec3 depthRow = vec3(pass.LightViewProjection[0].z, pass.LightViewProjection[1].z, pass.LightViewProjection[2].z);
	vec3 projected = (pass.LightViewProjection * vec4(world, 1.0)).xyz;
	return ScatterThrough(bleed, SunBuried(shadowImage, projected, length(depthRow), pass.Shadow.y));
}

// How strongly the surface at a pixel reflects head on.
vec3 BaseReflectance(vec3 albedo, vec4 packed, vec4 material) {
	return mix(vec3(0.04), albedo, SurfaceMetalness(packed.a, material.g)) * SurfaceSpecular(packed.a, material.a);
}

// What lamp `index` does to the surface at `world`, without its shadow. The light of the
// frame, a lamp's shadow and its own capture all ask this, so that they cannot differ.
LampLight LampOnto(
	int index, vec3 world, vec3 view, vec3 normal, vec3 albedo, vec4 packed, vec4 material, SurfaceScatter scatter
) {
	vec3 offset = lights.Position[index].xyz - world;
	float range = lights.Position[index].w;
	float away = length(offset);
	if (range <= 0.0 || away > range) return LampLight(vec3(0.0), vec3(0.0));
	vec3 toLight = offset / max(away, 1e-4);
	float ratio = away / range;
	float window = max(1.0 - ratio * ratio, 0.0);
	float falloff = window * window / (1.0 + away * away);
	float cone = lights.Direction[index].w;
	if (cone > -1.0) {
		float aligned = dot(-toLight, normalize(lights.Direction[index].xyz));
		falloff *= smoothstep(cone, mix(cone, 1.0, 0.1), aligned);
	}
	vec3 arriving = lights.Colour[index].rgb * falloff;
	LampLight lamp = LightFromLamp(
		normal, view, toLight, away, abs(lights.Colour[index].w), arriving, albedo,
		BaseReflectance(albedo, packed, material), clamp(material.r, 0.045, 1.0),
		SurfaceMetalness(packed.a, material.g), SurfaceThinLeaf(packed.a, material.g)
	);
	if (Scatters(scatter)) {
		vec3 matte = albedo * (1.0 - SurfaceMetalness(packed.a, material.g));
		lamp.Matte += matte * arriving * ScatterBleed(ScatterReach(scatter.Bleed, matte), dot(normal, toLight));
		lamp.Shine += arriving * ScatterFlash(scatter, normal, view, toLight, albedo, clamp(material.r, 0.045, 1.0));
	}
	return lamp;
}

// All the lamps, without their shadows. `Colour.w`, a lamp's radius, is below zero for one whose
// shine its shadow pass adds where it is lit: a bright one could not be taken away again without
// a trace.
vec3 LocalLight(
	vec3 world, vec3 view, vec3 normal, vec3 albedo, vec4 packed, vec4 material, SurfaceScatter scatter
) {
	vec3 total = vec3(0.0);
	for (int index = 0; index < MAX_LIGHTS; index++) {
		if (index >= int(lights.Count.x)) {
			break;
		}
		LampLight lamp = LampOnto(index, world, view, normal, albedo, packed, material, scatter);
		total += lights.Colour[index].w < 0.0 ? lamp.Matte : lamp.Matte + lamp.Shine;
	}
	return total;
}

// What stands close by in the picture leaves of the sun. `ContactQuad` compares neighbours, so
// this comes before any pixel is done.
float ContactShade(vec4 packed, float depth) {
	if (pass.Direct.w <= 0.0) return 1.0;
	float lit = 1.0;
	if (depth < pass.Planes.y && packed.a >= 0.5) {
		vec3 normal = normalize(packed.xyz * 2.0 - 1.0);
		vec3 toLight = -normalize(pass.Direction.xyz);
		float facing = dot(normal, toLight);
		// A leaf is lit from either side.
		if (facing < 0.0 && SurfaceLetsThrough(packed.a)) {
			normal = -normal;
			facing = -facing;
		}
		if (facing > 0.0)
			lit = ContactLit(
				depthImage, pass.InverseViewProjection, pass.CameraDepth, pass.Fog.zw, inUv, depth, normal, toLight,
				pass.Direct.w
			);
	}
	return ContactQuad(lit, depth);
}

vec4 ShadeDeferred(out vec4 directionalResponse) {
	directionalResponse = vec4(0.0, 0.0, 0.0, 1.0);
	vec2 geometryUv = inUv * pass.Target.zw;
	vec4 albedo = texture(albedoImage, geometryUv);
	vec4 packed = texture(normalImage, geometryUv);
	vec3 packedNormal = packed.xyz * 2.0 - 1.0;
	float depth = texture(depthImage, inUv).r;
	float contact = ContactShade(packed, depth);
	if (depth >= pass.Planes.y) {
		return vec4(pass.FogColour.rgb, 1.0);
	}
	// Depth with no material normal carries authored final colour in emissive.
	// Its alpha is the surface's User tag for passes, not coverage.
	if (packed.a < 0.5) {
		return vec4(texture(emissiveImage, geometryUv).rgb, SurfaceFinishedAlpha(packed.a, albedo.a));
	}

	vec3 normal = normalize(packedNormal);
	vec4 material = texture(materialImage, geometryUv);
	vec3 emissive = texture(emissiveImage, geometryUv).rgb;
	float occlusion = material.b * texture(occlusionImage, inUv).r;
	float roughness = clamp(material.r, 0.045, 1.0);
	float metalness = SurfaceMetalness(packed.a, material.g);
	vec3 toLight = -normalize(pass.Direction.xyz);
	vec3 world = WorldAt(inUv, depth);
	vec3 viewDirection = normalize(pass.Eye.xyz - world);
	vec3 halfway = normalize(viewDirection + toLight);
	float lambert = max(dot(normal, toLight), 0.0);
	vec3 baseReflectance = BaseReflectance(albedo.rgb, packed, material);
	bool leaf = SurfaceThinLeaf(packed.a, material.g) > 0.0;
	float slant = max(dot(halfway, viewDirection), 0.0);
	vec3 fresnel = leaf ? LeavesFresnel(slant, baseReflectance, roughness) : FresnelSchlick(slant, baseReflectance);
	vec3 specular = fresnel * (leaf
		? LeavesMirror(dot(normal, viewDirection), dot(normal, toLight)) * pass.Direct.rgb
		: SunHighlight(normal, viewDirection, toLight, roughness, pass.Direct.rgb));
	vec3 diffuse = albedo.rgb * (1.0 - fresnel) * (1.0 - metalness);
	vec3 throughAir = SunThroughAir(world);
	vec3 around = LightAround(normal, world, pass.OutdoorAmbient.rgb, pass.Direct.rgb * throughAir);
#ifndef RAY_LIGHTING
	around *= SurfaceLetsThrough(packed.a) ? CrownSkyOnLeaf(world, material.b) : CrownSky(world);
#endif
	vec3 ambient = AmbientRadiance(albedo.rgb, metalness, pass.Ambient.rgb, around, occlusion);
	vec3 unshadowedDirect = diffuse * lambert * pass.Direct.rgb + specular;
	// Light through a leaf comes from its far side.
	float through = SurfaceTransmission(packed.a, material.g, normal, viewDirection, toLight);
	unshadowedDirect += albedo.rgb * through * pass.Direct.rgb;
	// Kilometres off the place may lie metres under the surface it is on, which would shade
	// itself. So the shadow is asked as much nearer to the sun as that can be.
	float buried = DepthSlack(pass.InverseViewProjection, pass.Planes.w, inUv, depth) *
		max(abs(dot(normal, viewDirection)), 0.1) / max(abs(dot(normal, toLight)), 0.1);
	float shadowVisibility = ShadowFactor(world + toLight * buried, normal);
	// What clear things leave of each colour of the sun.
	vec3 tint = vec3(1.0);
#ifndef RAY_LIGHTING
	if (beams.SunCascade.w > 0.5)
		tint = SunTint(sunTintImage, (pass.LightViewProjection * vec4(world, 1.0)).xyz, beams.SunCascade.x > 0.5);
#else
	ivec2 rayTexel = ivec2(gl_FragCoord.xy);
	vec4 seen = texelFetch(rayVisibilityImage, rayTexel, 0);
	vec4 bounced = texelFetch(rayBounceImage, rayTexel, 0);
	vec4 reflected = texelFetch(rayReflectionImage, rayTexel, 0);
	vec3 aside = world - WorldAt(vec2(0.5) + pass.Fog.zw * vec2(0.5, -0.5), depth);
	vec3 sun = min(seen.rgb, vec3(mix(1.0, shadowVisibility, PlantsMapped(aside, depth, pass.Shadow.wz))));
	sun = mix(vec3(shadowVisibility), sun, seen.a);
	shadowVisibility = max(sun.r, max(sun.g, sun.b));
	if (shadowVisibility > 0.0) tint = sun / shadowVisibility;
	bool occludes = bounced.r < 0.0;
	float occluded = occludes ? bounced.a : 0.0;
	float open_ = bounced.g;
	if (occludes) bounced = vec4(0.0);
	// Traced occlusion takes the place of the screen's; baked occlusion stays.
	vec3 open = (pass.Ambient.rgb + around) *
		mix(occlusion, open_ * material.b, occluded);
	vec3 response = LayerReflectance(baseReflectance, roughness, max(dot(normal, viewDirection), 0.0));
	// Bounced light stands for the ambient of both layers, and a reflection then
	// for the specular one's. With neither this is `AmbientRadiance`.
	vec3 specularAmbient = mix(mix(vec3(0.04), albedo.rgb, metalness) * metalness * open, response * bounced.rgb, bounced.a);
	ambient = albedo.rgb * (1.0 - metalness) * mix(open, bounced.rgb, bounced.a) +
		mix(specularAmbient, response * reflected.rgb, reflected.a);
#endif
	// A map that is fine enough shows the same leaves again, so the darker one counts.
	shadowVisibility = min(shadowVisibility, SurfaceSunlit(packed.a, material.a));
	shadowVisibility = min(shadowVisibility, contact);
	if (pass.Ambient.w > 0.0) {
		float facing = dot(normal, toLight);
		shadowVisibility *= MicroLit(material.b, leaf ? abs(facing) : facing, pass.Ambient.w);
	}
	vec3 arriving = tint * WeatherShadowFactor(world) * throughAir;
	vec3 transmittedDirect = unshadowedDirect * arriving;
	vec3 direct = transmittedDirect * shadowVisibility;
	SurfaceScatter scatter = ScatterAt(geometryUv, packed, world);
	vec3 lit = ambient + direct + LocalLight(world, viewDirection, normal, albedo.rgb, packed, material, scatter) + emissive;
	if (Scatters(scatter)) {
		float through = scatter.Bleed > 0.0 ? SunThrough(world, scatter.Bleed) : 0.0;
		lit += pass.Direct.rgb * arriving *
			SunScatterSeen(
				scatter, normal, viewDirection, toLight, albedo.rgb, metalness, roughness, shadowVisibility, through
			);
	}
	float fog = FogShare(pass.Fog.xy, distance(world, pass.Eye.xyz));
	// Fog attenuates the directional term; its own colour does not change with shadows.
	directionalResponse = vec4(transmittedDirect * (1.0 - fog), shadowVisibility);
	return vec4(mix(lit, pass.FogColour.rgb, fog), albedo.a);
}

vec4 ShadeDeferred() {
	vec4 directionalResponse;
	return ShadeDeferred(directionalResponse);
}
