#version 450
#extension GL_GOOGLE_include_directive : require

// Puts bounced light over the lit image, in the place of the flat ambient light that image has.
//
// The lit image holds `AmbientRadiance` times what the screen's occlusion leaves of it. This adds
// the difference to what is known better, and the target is blended by adding, so the difference
// may be below nought.
//
// A metal gives back what is round it and nothing else, so where a baked `ReflectionProbe` says what
// that is, the metal keeps no light of this kind: `screen-space-reflections` adds the reflection after.

#define BOUNCE_SET 2
#define BOUNCE_VALUES set = 3, binding = 0
#define BOUNCE_IMAGES 0
#define BOUNCE_PROBES 7
#include "bounced-light.glsl"
#define REFLECTION_VALUES set = 3, binding = 3
#include "reflection-probes.glsl"
#include "fog.glsl"

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 2) uniform sampler2D materialImage;
layout(set = 2, binding = 3) uniform sampler2D albedoImage;
layout(set = 2, binding = 4) uniform sampler2D occlusionImage;
layout(set = 2, binding = 5) uniform sampler2D crownImage;
layout(set = 2, binding = 6) uniform sampler2D gatheredImage;

layout(set = 3, binding = 1) uniform StepValues {
	// x: 0 to put the light of the probes in, 1 to add what the trace found once they are. y: 1 for
	// the last of them, which leaves the metals without.
	vec4 Step;
	// xy the size of what the trace found, zw one texel of it.
	vec4 Gathered;
} step_;

#define PLACE_SET 3
#define PLACE_BINDING 2
#include "engine-place-rows.glsl"
#include "engine-air.glsl"
#define CROWN_IMAGE crownImage
#define CROWN_FRAME bounce.Crowns
#include "crown-sky.glsl"

// What the trace found for a pixel, from the texels round it that lie on its surface.
vec4 GatheredAt(BounceSurface surface) {
	vec2 place = inUv * step_.Gathered.xy - 0.5;
	ivec2 low = ivec2(floor(place));
	vec2 share = place - vec2(low);
	vec4 light = vec4(0.0);
	float total = 0.0;
	for (int corner = 0; corner < 4; corner++) {
		ivec2 off = ivec2(corner & 1, corner >> 1);
		ivec2 at = clamp(low + off, ivec2(0), ivec2(step_.Gathered.xy) - 1);
		BounceSurface other = BounceSurfaceAt((vec2(at) + 0.5) * step_.Gathered.zw);
		if (!other.Lit) continue;
		vec2 near = mix(1.0 - share, share, vec2(off));
		float apart = abs(dot(other.Place - surface.Place, surface.Normal)) / (0.01 * surface.Depth + 0.01);
		float weight = (near.x * near.y + 0.02) * (exp(-apart) + 1e-4) *
			(pow(max(dot(surface.Normal, other.Normal), 0.0), 8.0) + 1e-4);
		light += texelFetch(gatheredImage, at, 0) * weight;
		total += weight;
	}
	return total > 0.0 ? light / total : vec4(0.0, 0.0, 0.0, 1.0);
}

void main() {
	outColour = vec4(0.0);
	BounceSurface surface = BounceSurfaceAt(inUv);
	if (!surface.Lit) return;
	vec2 geometry = inUv * bounce.Geometry.xy;
	vec4 material = textureLod(materialImage, geometry, 0.0);
	vec4 albedo = textureLod(albedoImage, geometry, 0.0);
	float normalAlpha = textureLod(normalImage, geometry, 0.0).a;
	float metalness = SurfaceMetalness(normalAlpha, material.g);
	float mirrors = step_.Step.y * metalness;
	if (mirrors > 0.0)
		mirrors *= ReflectionWeight(material.r) * ReflectionsKnown(ReflectionAsked(surface.Place, surface.Normal));
	// Nothing comes in the place of the flat light here.
	if (mirrors <= 0.0 && step_.Step.x < 0.5 && bounce.OutdoorAmbient.w < 0.5) return;
	float occluded = textureLod(occlusionImage, inUv, 0.0).r;
	float crowns = SurfaceLetsThrough(normalAlpha) ? CrownSkyOnLeaf(surface.Place, material.b) : CrownSky(surface.Place);
	vec3 sun = bounce.Direct.rgb * SunThroughAir(surface.Place);
	vec3 even = bounce.Ambient.rgb +
		LightAround(surface.Normal, surface.Place, bounce.OutdoorAmbient.rgb, sun) * crowns;
	vec4 probes = ProbeLight(surface.Place, surface.Normal, BounceToEye(surface.Place));
	vec3 known = mix(even, probes.rgb, probes.a);
	// What the image has of this light, and what it is to have.
	vec3 held, light;
	if (step_.Step.x < 0.5) {
		held = even * occluded;
		light = known * occluded;
	} else {
		vec4 found = GatheredAt(surface);
		held = known * occluded;
		light = found.rgb + known * found.a;
	}
	// What `AmbientRadiance` scales its light by.
	vec3 mirrored = mix(vec3(0.04), albedo.rgb, metalness);
	vec3 matte = mix(albedo.rgb, mirrored, metalness);
	float fog = FogShare(bounce.Fog.xy, distance(surface.Place, bounce.Eye.xyz));
	outColour = vec4(((light - held) * matte - light * mirrored * mirrors) * material.b * (1.0 - fog), 0.0);
}
