#version 450
#extension GL_GOOGLE_include_directive : require

// Lights a part's impostor where it is drawn, for the pictures that have no G-buffer.
#include "impostor-look.glsl"
#include "foliage-fade.glsl"
layout(set = 2, binding = 3) uniform sampler2D shadowImage;
#define PORTAL_BEAM_SAMPLER_BINDING 4
#define WEATHER_SHADOW_SAMPLER_BINDING 5
#define CROWN_ROWS_BINDING 6
#include "picture-lighting.glsl"

layout(location = 0) out vec4 outColour;

// As in `part-impostor.frag`.
layout(set = 3, binding = 3) uniform Material {
	mat4 ViewProjection;
	vec4 Surface;
} material;

void main() {
	if (FoliageFaded(inFade)) discard;
	ImpostorHit hit = LookIntoImpostor();
	vec3 world = ImpostorWorld(hit);
	if (inFade != 0u) hit.Point += normalize(inEye.xyz) * material.Surface.y;
	gl_FragDepth = ImpostorDepth(material.ViewProjection, ImpostorWorld(hit));
	vec3 toEye = pass.Eye.xyz - world;
	float away = max(length(toEye), 1e-4);
	vec3 lit = PictureLight(
		world,
		hit.Normal,
		hit.Normal,
		toEye / away,
		ImpostorSeen(hit.Colour * inTint, material.Surface.z),
		clamp(hit.Traits.x, 0.045, 1.0),
		hit.Traits.y,
		hit.Traits.z,
		material.Surface.x
	);
	outColour = vec4(ThroughAir(mix(lit, pass.FogColour.rgb, PictureFog(away)), world), 1.0);
}
