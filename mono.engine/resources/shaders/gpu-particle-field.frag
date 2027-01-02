#version 450
#extension GL_GOOGLE_include_directive : require
layout(location = 0) in vec2 inTexCoord;
layout(location = 1) in vec4 inColour;
layout(location = 2) in vec3 inWorldPosition;
layout(set = 2, binding = 0) uniform sampler2D particleTexture;
layout(set = 3, binding = 0) uniform Material { vec4 Flags, Illumination, FogColour, Fog, Eye; } material;
#define MEDIUM_LIGHTS_BINDING 1
#define MEDIUM_SHADOW_BINDING 2
#define MEDIUM_SHADOW_SAMPLER 1
#include "medium-lighting.glsl"
#include "surface-effect.glsl"
#include "content-hook.glsl"
#include "fog.glsl"

layout(location = 0) out vec4 outColour;
void main() {
	vec4 result = texture(particleTexture, inTexCoord) * inColour;
	result.a *= 1.0 - smoothstep(0.42, 1.0, length(inTexCoord - vec2(0.5)) * 2.0);
#ifndef CONTENT_HOOK
	// The corners of the square are empty, and lamps are dear. What follows adds no coverage.
	if (result.a < 0.00001) discard;
#endif
	if (material.Flags.z > 0.0)
		result.rgb *= mix(vec3(1.0), material.Illumination.rgb + MediumLocalLight(inWorldPosition), material.Flags.z);
	result = ApplyContentHook(
		result, inTexCoord, inWorldPosition, normalize(inWorldPosition - material.Eye.xyz), material.Fog.w
	);
	float fog = FogShare(material.Fog.xy, distance(inWorldPosition, material.Eye.xyz));
	result.rgb = mix(result.rgb, material.FogColour.rgb, fog);
	// Fog z is the field's grade and w its clock; Eye w is a capture atlas
	// cell's corner, packed for `CapturePixel`.
	result.rgb = ContentGrade(result.rgb, CapturePixel(gl_FragCoord.xy, material.Eye.w), material.Fog.z, material.Fog.w);
	if (result.a < 0.00001) discard;
	result.rgb *= result.a; result.a *= 1.0 - material.Flags.y; outColour = result;
}
