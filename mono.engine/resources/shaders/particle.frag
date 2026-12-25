#version 450
#extension GL_GOOGLE_include_directive : require

// One particle's fragment: the texture, tinted.
//
// A particle has no normal, so environmental light is sampled as one
// orientation-free value per emitter, and local lights add an orientation-free
// term at each fragment from `medium-lighting.glsl`, shadowed by the frame's
// local shadow atlas. `LightInfluence` scales both.

layout(location = 0) in vec2 inTexCoord;
layout(location = 1) in vec4 inColour;
layout(location = 2) in vec3 inWorldPosition;

layout(set = 2, binding = 0) uniform sampler2D particleTexture;
// Metres along the lens to the solid scene and its water.
layout(set = 2, binding = 2) uniform sampler2D sceneBehind;

layout(set = 3, binding = 0) uniform Material {
	// x: whether `particleTexture` holds this emitter's texture. An untextured
	// emitter draws its colour as a flat quad unless the emitter requests the
	// analytic soft-disc mask. y: the blend from alpha to additive. z: lighting
	// influence. w: requested analytic soft-disc mask for an untextured quad.
	vec4 Flags;
	vec4 Illumination;
	vec4 FogColour;
	vec4 Fog;
	// xyz: the eye. w: a capture atlas cell's corner, packed for `CapturePixel`.
	vec4 Eye;
	// The plane that gives a point's depth along the lens.
	vec4 Ahead;
	// x: one over the metres the quad fades over in front of a surface, or 0.
	// yz: texels of `sceneBehind` to a pixel.
	vec4 Fade;
} material;

#define MEDIUM_LIGHTS_BINDING 1
#define MEDIUM_SHADOW_BINDING 2
#define MEDIUM_SHADOW_SAMPLER 1
#include "medium-lighting.glsl"
#include "surface-effect.glsl"
#include "content-hook.glsl"
#include "fog.glsl"

layout(location = 0) out vec4 outColour;

// The one place a particle reads the depth of the scene.
//
// @return Metres along the lens to the solid thing or the water behind this pixel.
float MetresBehind() {
	return texelFetch(sceneBehind, ivec2(gl_FragCoord.xy * material.Fade.yz), 0).r;
}

void main() {
	// Fog z is the emitter's grade and w its clock. Swirl warps the lookup,
	// about the middle of the whole sheet for a flipbook.
	vec2 lookup = MirrorLookup(inTexCoord, material.Fog.z, material.Fog.w);
	vec4 texel = material.Flags.x > 0.5 ? texture(particleTexture, lookup) : vec4(1.0);
	vec4 result = texel * inColour;
	if (material.Flags.x < 0.5 && material.Flags.w > 0.5) {
		float radius = length(inTexCoord - vec2(0.5)) * 2.0;
		result.a *= 1.0 - smoothstep(0.42, 1.0, radius);
	}
	result.rgb *= mix(vec3(1.0), material.Illumination.rgb + MediumLocalLight(inWorldPosition), material.Flags.z);

	result = ApplyContentHook(
		result, inTexCoord, inWorldPosition, normalize(inWorldPosition - material.Eye.xyz), material.Fog.w
	);

	// After the hook, which may set a coverage of its own.
	if (material.Fade.x > 0.0) {
		float gap = MetresBehind() - dot(material.Ahead, vec4(inWorldPosition, 1.0));
		result.a *= smoothstep(0.0, 1.0, gap * material.Fade.x);
	}

	float fog = FogShare(material.Fog.xy, distance(inWorldPosition, material.Eye.xyz));
	result.rgb = mix(result.rgb, material.FogColour.rgb, fog);
	result.rgb = ContentGrade(result.rgb, CapturePixel(gl_FragCoord.xy, material.Eye.w), material.Fog.z, material.Fog.w);

	// **Discarded below a thousandth rather than blended.** A fully transparent
	// particle still costs a blend and a depth test, and the tail of every fading
	// effect is thousands of them - so the discard is not tidiness, it is the
	// difference between paying for the particles you can see and paying for
	// every particle that has not been retired yet.
	//
	// Not a `Clip` mode and not authored: this is below what an 8-bit target can
	// represent at all, so nothing visible is being thrown away.
	if (result.a < 0.001) {
		discard;
	}

	// Premultiplied output makes `LightEmission` continuous. The pipeline uses
	// ONE and ONE_MINUS_SRC_ALPHA, so reducing the output alpha preserves more
	// of the destination while the source contribution stays fixed. At one this
	// is additive; at zero it is ordinary alpha blending.
	result.rgb *= result.a;
	result.a *= 1.0 - material.Flags.y;
	outColour = result;
}
