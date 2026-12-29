#version 450
#extension GL_GOOGLE_include_directive : require

// Lights a plant's impostor where it is drawn, as `foliage-forward.frag` does its mesh.
#include "impostor-look.glsl"
#include "foliage-fade.glsl"
#include "impostor-crown.glsl"
layout(set = 2, binding = 3) uniform sampler2D shadowImage;
#define PORTAL_BEAM_SAMPLER_BINDING 4
#define WEATHER_SHADOW_SAMPLER_BINDING 5
#define CROWN_ROWS_BINDING 6
#include "plant-picture.glsl"

layout(location = 10) flat in vec3 inCrownScale;
layout(location = 11) flat in vec4 inCrownShift;
layout(location = 12) flat in vec3 inCrownShrink;
layout(location = 13) flat in vec3 inCrownSun;

// As in `foliage-impostor.frag`.
layout(set = 3, binding = 3) uniform Material {
	mat4 ViewProjection;
	vec4 Surface;
} material;

void main() {
	if (inFade != 0u && FoliagePieceFaded(inFade, FoliageClumpLot(inPoint, 7.0))) discard;
	ImpostorHit hit = LookIntoImpostor();
	vec3 world = ImpostorWorld(hit);
	gl_FragDepth = ImpostorDepth(material.ViewProjection, world);
	vec2 light = ImpostorCrown(hit, inCrownScale, inCrownShift, inCrownShrink, inCrownSun);
	float through = material.Surface.z * LeafLight(hit);
	vec3 colour = hit.Colour * mix(vec3(1.0), inTint, hit.Traits.w), toSun = ImpostorTurn(inTurn, inCrownSun);
	vec2 spread = SpreadSun(hit, through, toSun);
	through = spread.y;
	float sunlit = min(light.x * spread.x * SunOnLeafShare(hit, colour, through, material.Surface.x, toSun), 1.0);
	ShowPlant(
		world,
		ImpostorSeen(colour, material.Surface.y),
		hit.Normal,
		SpreadRoughness(material.Surface.x, hit.Together, through),
		min(hit.Traits.z, light.y),
		1.0 - sunlit,
		through
	);
}
