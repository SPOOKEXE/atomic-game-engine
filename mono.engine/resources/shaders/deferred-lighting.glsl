// Shared shading for native colour and optional unrounded capture responses.
#include "projection.glsl"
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

// `ray-trace`'s results. The last channel of each, and blue of the visibility for
// the sun, is how much it counts for against the rasteriser's own answer.
#ifdef RAY_LIGHTING
layout(set = 2, binding = 9) uniform sampler2D rayVisibilityImage;
layout(set = 2, binding = 10) uniform sampler2D rayBounceImage;
layout(set = 2, binding = 11) uniform sampler2D rayReflectionImage;
#include "environment-brdf.glsl"
#include "plant-shadow.glsl"
#else
// The crowns from above. Rays find the light of the sky themselves.
layout(set = 2, binding = 9) uniform sampler2D crownImage;
#endif

#define PORTAL_BEAM_SAMPLER_BINDING 7
#include "portal-shadow-beams.glsl"

layout(set = 3, binding = 0) uniform Pass {
	mat4 InverseViewProjection;
	mat4 LightViewProjection;
	// w: the `quantum` of `DepthSlack`.
	vec4 Planes;
	vec4 Target;
	vec4 Direction;
	vec4 Ambient;
	vec4 OutdoorAmbient;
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

float DistributionGGX(vec3 normal, vec3 halfway, float roughness) {
	float alpha = roughness * roughness;
	float alphaSquared = alpha * alpha;
	float normalHalf = max(dot(normal, halfway), 0.0);
	float denominator = normalHalf * normalHalf * (alphaSquared - 1.0) + 1.0;
	return alphaSquared / max(3.14159265 * denominator * denominator, 1e-5);
}

float GeometrySchlickGGX(float cosine, float roughness) {
	float radius = roughness + 1.0;
	float factor = radius * radius * 0.125;
	return cosine / max(cosine * (1.0 - factor) + factor, 1e-5);
}

vec3 FresnelSchlick(float cosine, vec3 base) {
	return base + (1.0 - base) * pow(clamp(1.0 - cosine, 0.0, 1.0), 5.0);
}

vec3 WorldAt(vec2 uv, float distance) {
	return WorldAtLinearDepth(pass.InverseViewProjection, pass.CameraDepth, pass.Fog.zw, uv, distance);
}

#include "directional-shadow.glsl"

float ShadowFactor(vec3 world, vec3 normal, vec3 toLight) {
    float nearVisibility =
        DirectionalShadowVisibility(shadowImage, pass.LightViewProjection, pass.Shadow, world, normal, toLight);
    if (pass.Shadow.x < 0.5) {
        return nearVisibility;
    }
    vec4 lightPosition = pass.LightViewProjection * vec4(world, 1.0);
    vec3 nearProjected = lightPosition.xyz / max(lightPosition.w, 1e-6);
    return SunCascade(nearVisibility, nearProjected, world, 1.0 - max(dot(normal, toLight), 0.0));
}

vec3 LocalLight(vec3 world, vec3 normal, vec3 albedo) {
	vec3 total = vec3(0.0);
	for (int index = 0; index < MAX_LIGHTS; index++) {
		if (index >= int(lights.Count.x)) {
			break;
		}
		vec3 offset = lights.Position[index].xyz - world;
		float range = lights.Position[index].w;
		float distanceToLight = length(offset);
		if (range <= 0.0 || distanceToLight > range) {
			continue;
		}
		vec3 direction = offset / max(distanceToLight, 1e-4);
		float lambert = max(dot(normal, direction), 0.0);
		float ratio = distanceToLight / range;
		float window = max(1.0 - ratio * ratio, 0.0);
		float falloff = window * window / (1.0 + distanceToLight * distanceToLight);
		float cone = lights.Direction[index].w;
		if (cone > -1.0) {
			float aligned = dot(-direction, normalize(lights.Direction[index].xyz));
			falloff *= smoothstep(cone, mix(cone, 1.0, 0.1), aligned);
		}
		total += albedo * lights.Colour[index].rgb * lambert * falloff;
	}
	return total;
}

vec4 ShadeDeferred(out vec4 directionalResponse) {
	directionalResponse = vec4(0.0, 0.0, 0.0, 1.0);
	vec2 geometryUv = inUv * pass.Target.zw;
	vec4 albedo = texture(albedoImage, geometryUv);
	vec4 packed = texture(normalImage, geometryUv);
	vec3 packedNormal = packed.xyz * 2.0 - 1.0;
	float depth = texture(depthImage, inUv).r;
	if (depth >= pass.Planes.y) {
		return vec4(pass.FogColour.rgb, 1.0);
	}
	// Depth with no material normal carries authored final colour in emissive.
	// Its alpha is the surface's User tag for passes, not coverage, so the lit
	// alpha is the albedo's as on every other pixel.
	if (packed.a < 0.5) {
		return vec4(texture(emissiveImage, geometryUv).rgb, albedo.a);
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
	vec3 baseReflectance = mix(vec3(0.04), albedo.rgb, metalness) * SurfaceSpecular(packed.a, material.a);
	vec3 fresnel = FresnelSchlick(max(dot(halfway, viewDirection), 0.0), baseReflectance);
	float distribution = DistributionGGX(normal, halfway, roughness);
	float geometry = GeometrySchlickGGX(max(dot(normal, viewDirection), 0.0), roughness) *
					 GeometrySchlickGGX(lambert, roughness);
	vec3 specular =
		distribution * geometry * fresnel / max(4.0 * max(dot(normal, viewDirection), 0.0) * lambert, 1e-4);
	vec3 diffuse = albedo.rgb * (1.0 - fresnel) * (1.0 - metalness);
	vec3 outdoor = pass.OutdoorAmbient.rgb;
#ifndef RAY_LIGHTING
	outdoor *= SurfaceLetsThrough(packed.a) ? CrownSkyOnLeaf(world, material.b) : CrownSky(world);
#endif
	vec3 ambient = AmbientRadiance(albedo.rgb, metalness, normal, pass.Ambient.rgb,
		outdoor, occlusion);
	vec3 unshadowedDirect = (diffuse * lambert + specular) * pass.Direct.rgb;
	// Light through a leaf comes from its far side, so the shadow is asked there.
	float through = SurfaceTransmission(packed.a, material.g, normal, viewDirection, toLight);
	unshadowedDirect += albedo.rgb * through * pass.Direct.rgb;
	// Kilometres off the place may lie metres under the surface it is on, which would shade
	// itself. So the shadow is asked as much nearer to the sun as that can be.
	float buried = DepthSlack(pass.InverseViewProjection, pass.Planes.w, inUv, depth) *
		max(abs(dot(normal, viewDirection)), 0.1) / max(abs(dot(normal, toLight)), 0.1);
	float shadowVisibility = ShadowFactor(
		world + toLight * buried, through > 0.0 && dot(normal, toLight) < 0.0 ? -normal : normal, toLight
	);
#ifdef RAY_LIGHTING
	ivec2 rayTexel = ivec2(gl_FragCoord.xy);
	vec4 seen = texelFetch(rayVisibilityImage, rayTexel, 0);
	vec4 bounced = texelFetch(rayBounceImage, rayTexel, 0);
	vec4 reflected = texelFetch(rayReflectionImage, rayTexel, 0);
	float sun = min(seen.r, mix(1.0, shadowVisibility, PlantsMapped(depth, pass.Shadow.wz)));
	shadowVisibility = mix(shadowVisibility, sun, seen.b);
	// Traced occlusion takes the place of the screen's; baked occlusion stays.
	vec3 open = (pass.Ambient.rgb + pass.OutdoorAmbient.rgb * max(normal.y, 0.0)) *
		mix(occlusion, seen.g * material.b, seen.a);
	vec3 response = LayerReflectance(baseReflectance, roughness, max(dot(normal, viewDirection), 0.0));
	// Bounced light stands for the ambient of both layers, and a reflection then
	// for the specular one's. With neither this is `AmbientRadiance`.
	vec3 specularAmbient = mix(mix(vec3(0.04), albedo.rgb, metalness) * metalness * open, response * bounced.rgb, bounced.a);
	ambient = albedo.rgb * (1.0 - metalness) * mix(open, bounced.rgb, bounced.a) +
		mix(specularAmbient, response * reflected.rgb, reflected.a);
#endif
	// A map that is fine enough shows the same leaves again, so the darker one counts.
	shadowVisibility = min(shadowVisibility, SurfaceSunlit(packed.a, material.a));
	vec3 transmittedDirect = unshadowedDirect * WeatherShadowFactor(world);
	vec3 direct = transmittedDirect * shadowVisibility;
	vec3 lit = ambient + direct + LocalLight(world, normal, diffuse) + emissive;
	float fog = FogShare(pass.Fog.xy, distance(world, pass.Eye.xyz));
	// Fog attenuates the directional term; its own colour does not change with shadows.
	directionalResponse = vec4(transmittedDirect * (1.0 - fog), shadowVisibility);
	return vec4(mix(lit, pass.FogColour.rgb, fog), albedo.a);
}

vec4 ShadeDeferred() {
	vec4 directionalResponse;
	return ShadeDeferred(directionalResponse);
}
