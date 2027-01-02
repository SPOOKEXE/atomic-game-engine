#version 450
#extension GL_GOOGLE_include_directive : require

// A mesh particle in a picture the forward shaders drew: a mirror's, or a face of a
// wormhole's cube. There are no surface images to write, so it is lit here.

layout(location = 0) in vec3 inNormal;
layout(location = 1) in vec2 inTexCoord;
layout(location = 2) in vec3 inWorld;
layout(location = 3) flat in vec4 inColour;

layout(location = 0) out vec4 outColour;

#include "particle-mesh-surface.glsl"
layout(set = 2, binding = 1) uniform sampler2D shadowImage;
#define WEATHER_SHADOW_SAMPLER_BINDING 2
#define CROWN_ROWS_BINDING 3
#include "picture-lighting.glsl"

layout(set = 3, binding = 2) uniform Material {
	vec4 Colour;
	vec4 Surface;
} material;

void main() {
	vec3 colour = inColour.rgb * material.Colour.rgb;
	float opacity = inColour.a;
	if (material.Colour.a > 0.5) {
		vec4 texel = texture(colourMap, inTexCoord);
		colour *= texel.rgb;
		opacity *= texel.a;
	}
	if (Dissolved(opacity, gl_FragCoord.xy)) discard;
	vec3 toEye = pass.Eye.xyz - inWorld;
	float away = max(length(toEye), 1e-4);
	vec3 normal = normalize(inNormal);
	vec3 lit = PictureLight(
		inWorld, normal, normal, toEye / away, colour, clamp(material.Surface.x, 0.045, 1.0), material.Surface.y,
		1.0, 1.0
	);
	lit += colour * material.Surface.z;
	outColour = vec4(ThroughAir(mix(lit, pass.FogColour.rgb, PictureFog(away)), inWorld), 1.0);
}
